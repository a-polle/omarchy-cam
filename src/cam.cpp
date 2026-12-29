#include "cam.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <unistd.h>

namespace Cam {
QString socketPath() { return qEnvironmentVariable("XDG_RUNTIME_DIR") + "/omarchy-cam.sock"; }

bool validHost(const QString &host) {
    static const QRegularExpression re("\\A[a-zA-Z0-9_][a-zA-Z0-9_.@:-]{0,252}\\z");
    return re.match(host).hasMatch();
}

static QByteArray run(QString cmd, QStringList args, int timeout = 4000) {
    QProcess p;
    p.start(cmd, args);
    if (!p.waitForFinished(timeout) || p.exitCode())
        return {};
    return p.readAllStandardOutput().trimmed();
}

// Exit code of a helper command, or -1 when it fails to start or misses its deadline.
static int execute(QString cmd, QStringList args, int timeout) {
    QProcess p;
    p.setProcessChannelMode(QProcess::ForwardedChannels);
    p.start(cmd, args);
    if (!p.waitForFinished(timeout)) {
        p.kill();
        p.waitForFinished(500);
        return -1;
    }
    return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
}

static QString line(QString path) {
    QFile f(path);
    return f.open(QFile::ReadOnly) ? QString::fromUtf8(f.readLine()).trimmed() : QString();
}

static QJsonObject inputs() {
    QJsonArray cameras, microphones;
    QDir dir("/sys/class/video4linux");
    for (auto &node : dir.entryList({"video*"}, QDir::Dirs)) {
        const auto base = dir.filePath(node);
        if (line(base + "/index") != "0")
            continue;
        QString name = line(base + "/name");
        QString path = "/dev/" + node;
        if (!QFile::exists(path))
            continue;
        QDir links("/dev/v4l/by-id");
        for (const auto &link : links.entryInfoList(QDir::Files | QDir::System)) {
            if (link.canonicalFilePath() == path) {
                path = link.filePath();
                break;
            }
        }
        QJsonObject entry{{"id", path}, {"name", name + " (" + node + ")"}};
        if (name.contains("IR Camera", Qt::CaseInsensitive))
            cameras.append(entry);
        else
            cameras.prepend(entry);
    }
    auto sources = QJsonDocument::fromJson(run("pactl", {"-f", "json", "list", "sources"})).array();
    for (QJsonValue source : sources) {
        auto id = source["name"].toString();
        if (id.isEmpty() || id.endsWith(".monitor"))
            continue;
        QJsonObject entry{{"id", id}, {"name", source["description"]}};
        if (id.startsWith("alsa_input.pci"))
            microphones.prepend(entry);
        else
            microphones.append(entry);
    }
    return {{"cameras", cameras}, {"microphones", microphones}};
}

// The whole exchange shares one deadline. A service that accepts the connection
// without answering counts as armed, because it may still hold the devices.
static QJsonObject status(int timeout = 1500, const QByteArray &request = "status") {
    const QDeadlineTimer deadline(timeout);
    QLocalSocket s;
    s.setReadBufferSize(4096);
    s.connectToServer(socketPath());
    if (!s.waitForConnected(qMin(timeout, 500)))
        return {{"armed", false}, {"streaming", false}};
    s.write(request + '\n');
    s.flush();
    while (!s.canReadLine() && !deadline.hasExpired())
        if (!s.waitForReadyRead(deadline.remainingTime()))
            break;
    if (s.canReadLine()) {
        const auto reply = QJsonDocument::fromJson(s.readLine()).object();
        if (reply.contains("armed"))
            return reply;
    }
    return {{"armed", true}, {"streaming", false}, {"stalled", true}};
}

static bool ready() {
    const auto now = status(500);
    return now["armed"].toBool() && !now["stalled"].toBool();
}

// Empty when systemd does not answer, so the caller cannot mistake that for stopped.
static QByteArray serviceState() {
    QProcess p;
    p.start("systemctl", {"--user", "is-active", "omarchy-cam.service"});
    return p.waitForFinished(2000) ? p.readAllStandardOutput().trimmed() : QByteArray();
}

static bool stopped(const QByteArray &state) {
    return state == "inactive" || state == "failed" || state == "unknown";
}

// systemctl fails for a unit that is already gone, which is as good as stopped.
static bool stopService() {
    const QStringList unit{"omarchy-cam.service"};
    int code = execute("systemctl", QStringList{"--user", "stop"} + unit, 6000);
    if (code == -1) {
        execute("systemctl", QStringList{"--user", "kill", "--signal=SIGKILL"} + unit, 2000);
        code = execute("systemctl", QStringList{"--user", "stop"} + unit, 2000);
    }
    return (code == 0 || stopped(serviceState())) && !status()["armed"].toBool();
}

static int follow() {
    QFileSystemWatcher changes({qEnvironmentVariable("XDG_RUNTIME_DIR")});
    QLocalSocket s;
    auto offline = [] {
        puts(R"({"armed":false,"streaming":false})");
        fflush(stdout);
    };
    auto connectHost = [&] {
        if (s.state() == QLocalSocket::UnconnectedState && QFile::exists(socketPath()))
            s.connectToServer(socketPath());
    };
    QObject::connect(&changes, &QFileSystemWatcher::directoryChanged, connectHost);
    QObject::connect(&s, &QLocalSocket::connected, [&] { s.write("follow\n"); });
    QObject::connect(&s, &QLocalSocket::disconnected, offline);
    QObject::connect(&s, &QLocalSocket::readyRead, [&] {
        while (s.canReadLine())
            fputs(s.readLine().constData(), stdout);
        fflush(stdout);
    });
    offline();
    connectHost();
    return QCoreApplication::exec();
}

static int fail(QString reason) {
    fprintf(stderr, "%s\n", qPrintable(reason));
    return 1;
}

static int output(QJsonValue value, bool json) {
    auto doc = value.isArray() ? QJsonDocument(value.toArray()) : QJsonDocument(value.toObject());
    if (json)
        puts(doc.toJson(QJsonDocument::Compact).constData());
    else if (value.isArray()) {
        for (QJsonValue row : value.toArray())
            printf("%-24s %s\n", qPrintable(row["name"].toString()), qPrintable(row["source"].toString()));
    } else {
        auto obj = value.toObject();
        for (const auto &key : obj.keys()) {
            if (obj[key].isArray()) {
                auto a = obj[key].toArray();
                printf("%s (%lld)\n", qPrintable(key), (long long)a.size());
                for (QJsonValue entry : a)
                    printf("  %s\n",
                           qPrintable(entry.isObject() ? entry["name"].toString() : entry.toString()));
            } else
                printf("%-16s %s\n", qPrintable(key), qPrintable(obj[key].toVariant().toString()));
        }
    }
    return 0;
}

int cli(QStringList args) {
    const auto cmd = args.takeFirst();
    const bool json = args.removeAll("--json");
    auto bin = QCoreApplication::applicationFilePath();
    if (cmd == "--help" || cmd == "help") {
        puts("omarchy-cam [open | home | watch [HOST] [--audio] | listen [HOST]]\n"
             "omarchy-cam devices|check|status [--json]\n"
             "omarchy-cam arm [--audio] [--lock] [--quality auto|low|high]\n"
             "omarchy-cam disarm\nVideo only unless --audio is specified. Configure inputs in This device.");
        return 0;
    }
    if (cmd == "--version")
        return puts("omarchy-cam " CAM_VERSION) < 0;
    if (cmd == "_follow")
        return follow();
    if (cmd == "_stream" && args.size() == 1)
        return relay(args.first());
    if (cmd == "_serve" && args.size() == 1)
        return serve(QJsonDocument::fromJson(args.first().toUtf8()).object());
    if (cmd != "arm" && !args.isEmpty())
        return fail("Unexpected arguments. See --help.");
    if (cmd == "status")
        return output(status(), json);
    if (cmd == "devices") {
        auto dir = QCoreApplication::applicationDirPath();
        auto script = dir + "/../share/omarchy-cam/machines";
        if (!QFile::exists(script))
            script = dir + "/machines";
        if (!QFile::exists(script))
            return fail("Machine discovery helper missing");
        QSettings prefs("omarchy", "cam");
        const auto last = prefs.value("last").toString();
        QJsonArray devices;
        for (auto row : run("bash", {script}, 12000).split('\n')) {
            auto fields = row.split('\t');
            if (fields.size() != 2 || !validHost(fields[0]))
                continue;
            QJsonObject entry{{"name", QString(fields[0])}, {"source", QString(fields[1])}};
            if (entry["name"].toString() == last)
                devices.prepend(entry);
            else
                devices.append(entry);
        }
        return output(devices, json);
    }
    if (cmd == "check") {
        auto info = inputs();
        QJsonArray missing;
        for (auto tool : {"ssh", "ffmpeg", "pactl", "systemd-run", "jq", "omarchy-system-lock"})
            if (QStandardPaths::findExecutable(tool).isEmpty())
                missing.append(tool);
        info["missing"] = missing;
        info["desktop"] = !run("systemctl", {"--user", "is-active", "graphical-session.target"}).isEmpty();
        info["vaapiDevice"] = QFile::exists("/dev/dri/renderD128");
        output(info, json);
        return !missing.isEmpty();
    }
    if (cmd == "disarm") {
        if (!status()["armed"].toBool() && stopped(serviceState()))
            return output(status(), json);
        if (!stopService())
            return fail("Cannot disarm camera");
        return output(status(), json);
    }
    if (cmd != "arm")
        return fail("Unknown command. See --help.");
    if (status()["armed"].toBool())
        return fail("Already armed. Disarm before changing inputs.");
    bool audio = args.removeAll("--audio"), lock = args.removeAll("--lock");
    QSettings prefs("omarchy", "cam");
    auto quality = prefs.value("quality", "auto").toString();
    if (args.size() == 2 && args.first() == "--quality")
        quality = args.last();
    else if (!args.isEmpty())
        return fail("Unexpected arguments. See --help.");
    if (!QStringList{"auto", "low", "high"}.contains(quality))
        return fail("Unknown quality");
    auto info = inputs();
    auto choose = [&](QString key) {
        auto list = info[key + "s"].toArray();
        auto wanted = prefs.value(key).toString();
        for (QJsonValue entry : list)
            if (wanted.isEmpty() || entry["id"].toString() == wanted)
                return entry["id"].toString();
        return QString();
    };
    auto camera = choose("camera"), mic = audio ? choose("microphone") : QString();
    if (audio && mic.isEmpty())
        return fail("Selected microphone unavailable");
    if (camera.isEmpty() && !audio)
        return fail("Selected camera unavailable");
    if (run("systemctl", {"--user", "is-active", "graphical-session.target"}) != "active")
        return fail("Log in to the Omarchy desktop first");
    // Until confirmed, the service refuses to stream, and it ends by itself. So one that
    // starts after this command has given up, or outlives it, does not stay available.
    QJsonObject config{{"camera", camera}, {"microphone", mic}, {"quality", quality}, {"confirm", true}};
    QStringList launch{"--user",
                       "--collect",
                       "--quiet",
                       "--unit=omarchy-cam",
                       "--property=PartOf=graphical-session.target",
                       "--property=TimeoutStopSec=3",
                       "--",
                       bin,
                       "_serve",
                       QString(QJsonDocument(config).toJson(QJsonDocument::Compact))};
    if (execute("systemd-run", launch, 8000) != 0) {
        // systemd may have taken the request before the launcher failed or timed out.
        if (!stopService())
            return fail("Camera startup failed. Could not confirm disarm. Check omarchy-cam status.");
        return fail("Unable to start home camera service");
    }
    const QDeadlineTimer startup(6000);
    bool armed = ready();
    while (!armed && !startup.hasExpired()) {
        QThread::msleep(100);
        armed = ready();
    }
    if (!armed) {
        if (!stopService())
            return fail("Camera startup timed out. Could not confirm disarm. Check omarchy-cam status.");
        return fail("Camera service unavailable. Check journalctl --user -u omarchy-cam");
    }
    auto confirm = [&] {
        const auto now = status(1500, "confirm");
        if (now["armed"].toBool() && !now["stalled"].toBool())
            return output(now, json);
        if (!stopService())
            return fail("Camera startup failed. Could not confirm disarm. Check omarchy-cam status.");
        return fail("Camera service unavailable. Check journalctl --user -u omarchy-cam");
    };
    if (lock) {
        execute("omarchy-system-lock", {}, 6000);
        const QDeadlineTimer verify(5000);
        while (!verify.hasExpired()) {
            if (execute("omarchy-hyprland-session-locked", {}, qMin<qint64>(1500, verify.remainingTime())) == 0)
                return confirm();
            QThread::msleep(200);
        }
        if (!stopService())
            return fail("Could not verify screen lock or disarm. Check omarchy-cam status now.");
        return fail("Could not verify screen lock. Camera disarmed.");
    }
    return confirm();
}
} // namespace Cam
