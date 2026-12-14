#pragma once
#include <QJsonObject>
#include <QStringList>

namespace Cam {
QString socketPath();
QStringList capture(const QJsonObject &config, QString mode, bool hardware);
bool validHost(const QString &host);
int cli(QStringList args);
int serve(QJsonObject config);
int relay(const QString &mode);
} // namespace Cam
