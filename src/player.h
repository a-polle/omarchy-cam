#pragma once
#include <QImage>
#include <QQuickPaintedItem>
#include <QProcess>
#include <QTimer>
#include <mpv/client.h>
#include <mpv/render.h>

class Player : public QQuickPaintedItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(CamPlayer)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool live READ live NOTIFY changed)
    Q_PROPERTY(QString stats READ stats NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY changed)
  public:
    Player();
    ~Player() override;
    void paint(QPainter *) override;
    bool running() const { return handle; }
    bool live() const { return playing; }
    bool muted() const { return silent; }
    void setMuted(bool);
    QString stats() const { return detail; }
    QString error() const { return message; }
    QString mode() const { return channel; }
    Q_INVOKABLE void play(QString host, QString mode, QString previewCamera = {});
    Q_INVOKABLE void stop();
  signals:
    void changed();

  private:
    void events();
    void frame();
    void fail(QString reason);
    void metrics();
    mpv_handle *handle = nullptr;
    mpv_render_context *renderer = nullptr;
    int fd = -1;
    bool playing = false, silent = false;
    QProcess *source = nullptr;
    QTimer beat, deadline;
    QImage image;
    QString detail, message, channel;
};
