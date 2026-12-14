#include "backend.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

Backend::Backend(bool enabled) {
    if (!enabled)
        return;
    for (auto key : {"camera", "microphone", "quality", "last"})
        prefs[key] = settings.value(key, "");
    connect(&watcher, &QProcess::readyReadStandardOutput, this, [this] {
        while (watcher.canReadLine())
            status = QJsonDocument::fromJson(watcher.readLine()).object().toVariantMap();
        emit changed();
    });
    watcher.start(QCoreApplication::applicationFilePath(), {"_follow"});
    QTimer::singleShot(0, this, &Backend::refresh);
}

Backend::~Backend() {
    for (auto child : findChildren<QProcess *>()) {
        child->disconnect(this);
        if (child->state() != QProcess::NotRunning) {
            child->kill();
            child->waitForFinished(500);
        }
    }
    if (watcher.state() != QProcess::NotRunning) {
        watcher.kill();
        watcher.waitForFinished(500);
    }
}

void Backend::run(QStringList args, bool action) {
    auto child = new QProcess(this);
    if (action) {
        busy = true;
        error.clear();
        emit changed();
    }
    connect(child, &QProcess::finished, this, [this, child, args, action](int code) {
        child->deleteLater();
        if (action)
            busy = false;
        auto data = QJsonDocument::fromJson(child->readAllStandardOutput()).toVariant();
        if (args.first() == "check")
            inputs = data.toMap();
        if (args.first() == "devices")
            devices = data.toList();
        if (code != 0) {
            error = QString::fromUtf8(child->readAllStandardError()).trimmed();
            if (error.isEmpty())
                error = tr("Check dependencies with omarchy-cam check");
        } else if (action)
            status = data.toMap();
        emit changed();
    });
    connect(child, &QProcess::errorOccurred, this, [this, child, action](auto e) {
        if (e != QProcess::FailedToStart)
            return;
        if (action)
            busy = false;
        error = child->errorString();
        child->deleteLater();
        emit changed();
    });
    child->start(QCoreApplication::applicationFilePath(), args + QStringList{"--json"});
}

void Backend::refresh() {
    error.clear();
    run({"devices"});
    run({"check"});
}

void Backend::save(QString key, QString value) {
    prefs[key] = value;
    settings.setValue(key, value);
    settings.sync();
    emit changed();
}

void Backend::arm(bool audio, bool lock) {
    if (busy)
        return;
    QStringList args{"arm"};
    if (audio)
        args << "--audio";
    if (lock)
        args << "--lock";
    run(args, true);
}

void Backend::disarm() {
    if (!busy)
        run({"disarm"}, true);
}
