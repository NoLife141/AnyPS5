#pragma once

#include <QJsonObject>
#include <QLocalServer>

#include <functional>

namespace launcher {

QString dataDirectory(const QString& overridePath = {});
QString endpoint(const QString& directory);
QJsonObject callAgent(const QString& directory, const QJsonObject& request);

class Bridge : public QObject
{
public:
    using Dispatch = std::function<QJsonObject(const QJsonObject&)>;
    Bridge(const QString& directory, Dispatch dispatch, QObject* parent = nullptr);
    bool listening() const;

private:
    QLocalServer server_;
};

} // namespace launcher
