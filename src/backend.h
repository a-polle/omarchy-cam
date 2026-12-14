#pragma once
#include <QProcess>
#include <QSettings>
#include <QVariantMap>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList devices MEMBER devices NOTIFY changed)
    Q_PROPERTY(QVariantMap inputs MEMBER inputs NOTIFY changed)
    Q_PROPERTY(QVariantMap status MEMBER status NOTIFY changed)
    Q_PROPERTY(QVariantMap prefs MEMBER prefs NOTIFY changed)
    Q_PROPERTY(QString error MEMBER error NOTIFY changed)
    Q_PROPERTY(bool busy MEMBER busy NOTIFY changed)
  public:
    explicit Backend(bool enabled = true);
    ~Backend();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void save(QString key, QString value);
    Q_INVOKABLE void arm(bool audio, bool lock);
    Q_INVOKABLE void disarm();
  signals:
    void changed();

  private:
    void run(QStringList args, bool action = false);
    QProcess watcher;
    QSettings settings{"omarchy", "cam"};
    QVariantMap inputs, status, prefs;
    QVariantList devices;
    QString error;
    bool busy = false;
};
