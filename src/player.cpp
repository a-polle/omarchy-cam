#include "player.h"
#include "cam.h"
#include <QPainter>
#include <QJsonObject>
#include <sys/socket.h>
#include <unistd.h>

Player::Player() {
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [this] { fail(tr("Stream timed out")); });
    connect(&beat, &QTimer::timeout, this, [this] {
        if (source && source->state() == QProcess::Running)
            source->write(".");
        if (playing)
            metrics();
    });
}

Player::~Player() {
    stop();
    for (auto child : findChildren<QProcess *>()) {
        if (child->state() != QProcess::NotRunning) {
            child->kill();
            child->waitForFinished(500);
        }
    }
}

void Player::fail(QString reason) {
    stop();
    message = reason;
    emit changed();
}

void Player::play(QString host, QString mode, QString previewCamera) {
    stop();
    if (!QStringList{"video", "audio", "both"}.contains(mode))
        return fail(tr("Invalid mode"));
    bool preview = !previewCamera.isEmpty();
    if (!preview && !Cam::validHost(host))
        return fail(tr("Choose a device first"));
    channel = mode;
    handle = mpv_create();
    if (!handle)
        return fail(tr("Cannot create player"));
    for (auto key : {"config", "terminal", "input-default-bindings", "cache", "resume-playback", "ytdl"})
        mpv_set_option_string(handle, key, "no");
    mpv_set_option_string(handle, "vo", "libmpv");
    mpv_set_option_string(handle, "demuxer", "lavf");
    mpv_set_option_string(handle, "demuxer-lavf-format", "mpegts");
    mpv_set_option_string(handle, "demuxer-lavf-probesize", "100000");
    mpv_set_option_string(handle, "demuxer-lavf-analyzeduration", "0.3");
    mpv_set_option_string(handle, "demuxer-readahead-secs", "0.1");
    mpv_set_option_string(handle, "audio-buffer", "0.1");
    if (mpv_initialize(handle) < 0)
        return fail(tr("Cannot initialize player"));
    mpv_set_wakeup_callback(
        handle,
        [](void *p) {
            auto self = static_cast<Player *>(p);
            QMetaObject::invokeMethod(self, &Player::events, Qt::QueuedConnection);
        },
        this);
    mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_SW)},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (mpv_render_context_create(&renderer, handle, params) < 0)
        return fail(tr("Video output unavailable"));
    mpv_render_context_set_update_callback(
        renderer,
        [](void *p) {
            auto self = static_cast<Player *>(p);
            QMetaObject::invokeMethod(self, &Player::frame, Qt::QueuedConnection);
        },
        this);

    // Keep media entirely in kernel buffers between SSH and libmpv. Only
    // diagnostics travel through Qt. Close both endpoints on every stop.
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0)
        return fail(tr("Cannot create media pipe"));
    fd = pair[0];
    auto child = source = new QProcess(this);
    child->setChildProcessModifier([out = pair[1]] { dup2(out, STDOUT_FILENO); });
    connect(child, &QProcess::started, child, [out = pair[1]] { close(out); });
    connect(child, &QProcess::errorOccurred, this, [this, child, out = pair[1]](auto e) {
        if (e == QProcess::FailedToStart) {
            close(out);
            if (source == child)
                fail(child->errorString());
        }
    });
    connect(child, &QProcess::readyReadStandardError, this, [child] {
        auto log = child->property("log").toByteArray();
        child->setProperty("log", (log + child->readAllStandardError()).right(1200));
    });
    connect(child, &QProcess::finished, this, [this, child] {
        if (source != child)
            return;
        auto reason = QString::fromUtf8(child->property("log").toByteArray()).trimmed().right(600);
        fail(reason.isEmpty() ? tr("Stream ended") : reason);
    });
    if (preview) {
        child->start("ffmpeg", Cam::capture({{"camera", previewCamera}, {"quality", "low"}}, "video", false));
    } else {
        // The destination is a single SSH argument. Only fixed mode names
        // may appear in the command interpreted by the remote login shell.
        child->start("ssh", {"-T", "-oBatchMode=yes", "-oConnectTimeout=8", "-oServerAliveInterval=4",
                             "-oServerAliveCountMax=2", "--", host,
                             "exec \"$HOME/.local/bin/omarchy-cam\" _stream " + mode});
    }
    QByteArray url = "fd://" + QByteArray::number(fd);
    const char *load[] = {"loadfile", url.constData(), nullptr};
    mpv_command_async(handle, 0, load);
    beat.start(2000);
    deadline.start(18000);
    emit changed();
}

void Player::events() {
    while (handle) {
        auto event = mpv_wait_event(handle, 0);
        if (event->event_id == MPV_EVENT_NONE)
            break;
        if (event->event_id == MPV_EVENT_PLAYBACK_RESTART) {
            playing = true;
            deadline.stop();
            metrics();
        } else if (event->event_id == MPV_EVENT_END_FILE) {
            // Allow SSH to finish reporting remote errors first.
            QTimer::singleShot(250, source, [this, child = source] {
                if (source == child)
                    fail(tr("Media stream interrupted"));
            });
        }
    }
}

void Player::metrics() {
    int64_t w = 0, h = 0;
    double fps = 0, video = 0, audio = 0;
    mpv_get_property(handle, "width", MPV_FORMAT_INT64, &w);
    mpv_get_property(handle, "height", MPV_FORMAT_INT64, &h);
    mpv_get_property(handle, "container-fps", MPV_FORMAT_DOUBLE, &fps);
    mpv_get_property(handle, "video-bitrate", MPV_FORMAT_DOUBLE, &video);
    mpv_get_property(handle, "audio-bitrate", MPV_FORMAT_DOUBLE, &audio);
    detail = w ? QString("%1 × %2   ·   %3 fps").arg(w).arg(h).arg(qRound(fps)) : QString();
    if (video + audio > 0)
        detail +=
            (detail.isEmpty() ? "" : "   ·   ") + QString::number(qRound((video + audio) / 1000)) + " kb/s";
    emit changed();
}

void Player::frame() {
    if (!renderer || !(mpv_render_context_update(renderer) & MPV_RENDER_UPDATE_FRAME))
        return;
    if (!isVisible() || width() < 1 || height() < 1)
        return;
    const auto scale = std::min({1.0, 1280.0 / width(), 720.0 / height()});
    int size[] = {qMax(1, qRound(width() * scale)), qMax(1, qRound(height() * scale))};
    if (image.size() != QSize(size[0], size[1]))
        image = QImage(size[0], size[1], QImage::Format_RGB32);
    size_t stride = image.bytesPerLine();
    mpv_render_param params[] = {{MPV_RENDER_PARAM_SW_SIZE, size},
                                 {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char *>("bgr0")},
                                 {MPV_RENDER_PARAM_SW_STRIDE, &stride},
                                 {MPV_RENDER_PARAM_SW_POINTER, image.bits()},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_context_render(renderer, params);
    // libmpv leaves the fourth byte of bgr0 unspecified. Qt Quick may
    // composite that byte as alpha even on a nominally opaque surface.
    auto pixels = reinterpret_cast<QRgb *>(image.bits());
    for (int i = 0; i < size[0] * size[1]; ++i)
        pixels[i] |= 0xff000000;
    update();
}

void Player::paint(QPainter *p) {
    if (!image.isNull())
        p->drawImage(boundingRect(), image);
}

void Player::setMuted(bool value) {
    silent = value;
    if (handle)
        mpv_set_property_string(handle, "mute", value ? "yes" : "no");
    emit changed();
}

void Player::stop() {
    beat.stop();
    deadline.stop();
    if (fd >= 0)
        shutdown(fd, SHUT_RDWR);
    if (source) {
        auto old = source;
        source = nullptr;
        old->closeWriteChannel();
        if (old->state() == QProcess::NotRunning)
            old->deleteLater();
        else {
            connect(old, &QProcess::finished, old, &QObject::deleteLater);
            QTimer::singleShot(400, old, &QProcess::kill);
        }
    }
    if (renderer) {
        mpv_render_context_set_update_callback(renderer, nullptr, nullptr);
        mpv_render_context_free(renderer);
        renderer = nullptr;
    }
    if (handle) {
        mpv_set_wakeup_callback(handle, nullptr, nullptr);
        mpv_terminate_destroy(handle);
        handle = nullptr;
    }
    if (fd >= 0)
        close(fd);
    fd = -1;
    playing = silent = false;
    image = {};
    detail.clear();
    message.clear();
    channel.clear();
    update();
    emit changed();
}
