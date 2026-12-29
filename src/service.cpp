#include "cam.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QSocketNotifier>
#include <QTimer>
#include <unistd.h>
#include <fcntl.h>

namespace Cam {
class Power : public QObject {
    Q_OBJECT
    QDBusUnixFileDescriptor inhibitor;

  public:
    Power() {
        QDBusConnection::systemBus().connect("org.freedesktop.UPower", "/org/freedesktop/UPower",
                                             "org.freedesktop.DBus.Properties", "PropertiesChanged", this,
                                             SLOT(refresh()));
        refresh();
    }
    bool awake() const { return inhibitor.isValid(); }
  signals:
    void changed();
  private slots:
    void refresh() {
        QDBusInterface power("org.freedesktop.UPower", "/org/freedesktop/UPower", "org.freedesktop.UPower",
                             QDBusConnection::systemBus());
        auto battery = power.property("OnBattery");
        if (battery.isValid() && !battery.toBool()) {
            if (awake())
                return;
            QDBusInterface login("org.freedesktop.login1", "/org/freedesktop/login1",
                                 "org.freedesktop.login1.Manager", QDBusConnection::systemBus());
            QDBusReply<QDBusUnixFileDescriptor> reply =
                login.call("Inhibit", "sleep", "Omarchy Cam", "Home camera armed on AC power", "block");
            if (reply.isValid())
                inhibitor = reply.value();
        } else
            inhibitor = QDBusUnixFileDescriptor();
        emit changed();
    }
};

QStringList capture(const QJsonObject &config, QString mode, bool hardware) {
    bool video = mode != "audio", audio = mode != "video";
    auto quality = config["quality"].toString();
    bool low = quality == "low", high = quality == "high";
    QStringList args{"-nostdin", "-hide_banner", "-loglevel", "error"};
    if (video) {
        if (hardware)
            args << "-vaapi_device"
                 << "/dev/dri/renderD128";
        args << "-f"
             << "v4l2";
        if (!low)
            args << "-input_format"
                 << "mjpeg"
                 << "-framerate" << (high ? "30" : "15") << "-video_size"
                 << "1280x720";
        args << "-i" << config["camera"].toString();
    }
    if (audio)
        args << "-f"
             << "pulse"
             << "-i" << config["microphone"].toString();
    if (video) {
        QString filter = low ? "fps=12,scale=640:-2," : "scale=in_range=pc:out_range=tv,";
        args << "-vf" << filter + (hardware ? "format=nv12,hwupload" : "format=yuv420p");
        if (hardware)
            args << "-c:v"
                 << "h264_vaapi";
        else
            args << "-c:v"
                 << "libx264"
                 << "-preset"
                 << "ultrafast"
                 << "-tune"
                 << "zerolatency";
        args << "-bf"
             << "0"
             << "-g" << (high ? "30" : "15") << "-b:v"
             << (low    ? "480k"
                 : high ? "2400k"
                        : "1200k");
    }
    if (audio)
        args << "-c:a"
             << "aac"
             << "-ac"
             << "1"
             << "-ar"
             << "48000"
             << "-b:a"
             << "64k";
    args << "-f"
         << "mpegts"
         << "-muxdelay"
         << "0"
         << "-flush_packets"
         << "1"
         << "pipe:1";
    return args;
}

// Every client runs as this user, but a stuck one must not exhaust the service.
constexpr int maxClients = 16;
constexpr int requestTimeout = 2000;
constexpr int closeTimeout = 2000;
constexpr qint64 maxFollowerQueue = 64 * 1024;
// Longer than arm takes at most to start the service, lock the screen and verify that.
constexpr int confirmTimeout = 30000;

class Host : public QObject {
    QLocalServer server;
    QPointer<QLocalSocket> viewer;
    QProcess encoder;
    QJsonObject config, session;
    QTimer expiry, unconfirmed;
    Power power;
    QString mode;
    bool hardware = false, started = false;
    QByteArray errors;

    QByteArray snapshot() const {
        return QJsonDocument(QJsonObject{{"armed", true},
                                         {"streaming", bool(viewer)},
                                         {"mode", mode},
                                         {"audioAllowed", !config["microphone"].toString().isEmpty()},
                                         {"keepAwake", power.awake()},
                                         {"quality", config["quality"]}})
                   .toJson(QJsonDocument::Compact) +
               '\n';
    }
    void publish() {
        const auto data = snapshot();
        for (auto s : findChildren<QLocalSocket *>(Qt::FindDirectChildrenOnly)) {
            if (!s->property("follow").toBool())
                continue;
            if (s->bytesToWrite() > maxFollowerQueue)
                s->abort();
            else
                s->write(data);
        }
    }
    // Let queued bytes drain, but not forever when the client has stopped reading.
    static void close(QLocalSocket *s) {
        QTimer::singleShot(closeTimeout, s, [s] { s->abort(); });
        s->disconnectFromServer();
    }
    void end(QString reason = {}) {
        if (!viewer)
            return;
        auto s = viewer.data();
        viewer = nullptr;
        mode.clear();
        expiry.stop();
        if (encoder.state() != QProcess::NotRunning)
            encoder.kill();
        if (!reason.isEmpty() && !started)
            s->write("ERROR " + reason.toUtf8().simplified() + "\n");
        close(s);
        publish();
    }
    void start() {
        errors.clear();
        encoder.start("ffmpeg", capture(session, mode, hardware));
    }
    void accept(QLocalSocket *s) {
        if (findChildren<QLocalSocket *>(Qt::FindDirectChildrenOnly).size() >= maxClients) {
            connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            return s->abort();
        }
        s->setParent(this);
        s->setReadBufferSize(128);
        connect(s, &QLocalSocket::disconnected, this, [this, s] {
            if (s == viewer)
                end();
            s->deleteLater();
        });
        QTimer::singleShot(requestTimeout, s, [s] {
            if (!s->property("answered").toBool())
                s->abort();
        });
        connect(s, &QLocalSocket::readyRead, this, [this, s] {
            if (viewer == s) {
                s->readAll();
                expiry.start();
                return;
            }
            // One request per connection. Anything a follower or rejected client adds is dropped.
            if (s->property("answered").toBool()) {
                s->readAll();
                return;
            }
            if (!s->canReadLine())
                return;
            s->setProperty("answered", true);
            auto request = s->readLine().trimmed();
            if (request == "confirm")
                unconfirmed.stop();
            if (request == "status" || request == "follow" || request == "confirm") {
                s->setProperty("follow", request == "follow");
                s->write(snapshot());
                if (request != "follow")
                    close(s);
                return;
            }
            auto reject = [s](QByteArray message) {
                s->write("ERROR " + message + "\n");
                close(s);
            };
            if (request != "audio" && request != "video" && request != "both")
                return reject("Invalid mode");
            if (unconfirmed.isActive())
                return reject("Camera is still being armed. Try again in a moment");
            if (viewer || encoder.state() != QProcess::NotRunning)
                return reject("Camera already in use");
            if (request != "video" && config["microphone"].toString().isEmpty())
                return reject("Microphone access is disabled on this device");
            if (request != "audio" && config["camera"].toString().isEmpty())
                return reject("No camera selected");
            viewer = s;
            mode = request;
            session = config;
            hardware = mode != "audio" && QFile::exists("/dev/dri/renderD128");
            started = false;
            expiry.start();
            publish();
            start();
        });
    }

  public:
    explicit Host(QJsonObject options) : config(options) {
        expiry.setSingleShot(true);
        expiry.setInterval(12000);
        connect(&expiry, &QTimer::timeout, this, [this] { end("Connection timed out"); });
        connect(&unconfirmed, &QTimer::timeout, qApp, &QCoreApplication::quit);
        if (config["confirm"].toBool())
            unconfirmed.start(qEnvironmentVariableIntValue("OMARCHY_CAM_CONFIRM_MS") ?: confirmTimeout);
        connect(&power, &Power::changed, this, [this] { publish(); });
        connect(&server, &QLocalServer::newConnection, this, [this] {
            while (server.hasPendingConnections())
                accept(server.nextPendingConnection());
        });
        connect(&encoder, &QProcess::readyReadStandardOutput, this, [this] {
            auto data = encoder.readAllStandardOutput();
            if (!viewer || data.isEmpty())
                return;
            if (!started)
                viewer->write("OK\n");
            started = true;
            if (viewer->bytesToWrite() > 1024 * 1024)
                return end();
            viewer->write(data);
        });
        connect(&encoder, &QProcess::readyReadStandardError, this,
                [this] { errors = (errors + encoder.readAllStandardError()).right(1200); });
        connect(&encoder, &QProcess::errorOccurred, this, [this](auto e) {
            if (e == QProcess::FailedToStart)
                end(encoder.errorString());
        });
        connect(&encoder, &QProcess::finished, this, [this] {
            if (!viewer)
                return;
            if (!started && hardware) {
                hardware = false;
                start();
            } else if (!started && mode != "audio" && session["quality"] != "low") {
                session["quality"] = "low";
                start();
            } else
                end(errors.isEmpty() ? QString("Capture stopped") : QString(errors));
        });
    }
    bool listen() {
        server.setSocketOptions(QLocalServer::UserAccessOption);
        if (server.listen(socketPath()))
            return true;
        QLocalSocket check;
        check.connectToServer(socketPath());
        if (check.waitForConnected(300) || check.error() != QLocalSocket::ConnectionRefusedError)
            return false;
        return QLocalServer::removeServer(socketPath()) && server.listen(socketPath());
    }
};

int serve(QJsonObject config) {
    Host host(config);
    if (config.isEmpty() || !host.listen())
        return 1;
    return QCoreApplication::exec();
}

// SSH carries media on stdout. Heartbeats on stdin let the service release the
// camera even when a network failure leaves the SSH session half open.
int relay(const QString &mode) {
    if (mode != "video" && mode != "audio" && mode != "both")
        return 1;
    QLocalSocket socket;
    socket.connectToServer(socketPath());
    if (!socket.waitForConnected(800)) {
        fprintf(stderr, "Home camera is disarmed. Arm it on the camera laptop first.\n");
        return 1;
    }
    socket.setReadBufferSize(256 * 1024);
    QSocketNotifier input(STDIN_FILENO, QSocketNotifier::Read);
    QObject::connect(&input, &QSocketNotifier::activated, [&] {
        char buffer[128];
        if (read(STDIN_FILENO, buffer, sizeof buffer) <= 0)
            QCoreApplication::quit();
        else
            socket.write(".");
    });
    // A slow reader must never prevent us noticing EOF on stdin.
    fcntl(STDOUT_FILENO, F_SETFL, fcntl(STDOUT_FILENO, F_GETFL) | O_NONBLOCK);
    QSocketNotifier output(STDOUT_FILENO, QSocketNotifier::Write);
    output.setEnabled(false);
    bool header = true;
    QByteArray pending;
    auto drain = [&] {
        if (header) {
            if (!socket.canReadLine())
                return;
            auto reply = socket.readLine();
            if (reply != "OK\n") {
                fputs(reply.constData(), stderr);
                return QCoreApplication::exit(1);
            }
            header = false;
        }
        if (pending.isEmpty())
            pending = socket.readAll();
        if (!pending.isEmpty()) {
            auto n = write(STDOUT_FILENO, pending.constData(), pending.size());
            if (n > 0)
                pending.remove(0, n);
            else if (errno != EAGAIN && errno != EINTR)
                return QCoreApplication::quit();
        }
        output.setEnabled(!pending.isEmpty() || socket.bytesAvailable() > 0);
    };
    QObject::connect(&output, &QSocketNotifier::activated, drain);
    QObject::connect(&socket, &QLocalSocket::readyRead, drain);
    QObject::connect(&socket, &QLocalSocket::disconnected, [] { QCoreApplication::exit(1); });
    socket.write(mode.toUtf8() + "\n");
    return QCoreApplication::exec();
}
} // namespace Cam
#include "service.moc"
