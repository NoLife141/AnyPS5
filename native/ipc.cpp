#include "ipc.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QTimer>

#include <stdexcept>

namespace launcher {

QString dataDirectory(const QString& overridePath)
{
    const auto value = overridePath.isEmpty() ? qEnvironmentVariable("ANYKYTY_LAUNCHER_HOME") : overridePath;
    if (value.isEmpty())
        return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto info = QFileInfo(QDir::fromNativeSeparators(value));
    const auto canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

QString endpoint(const QString& directory)
{
    const auto key = QCryptographicHash::hash(directory.toUtf8(), QCryptographicHash::Sha256).toHex().left(20);
    return QStringLiteral("anykyty-launcher-") + QString::fromLatin1(key);
}

Bridge::Bridge(const QString& directory, Dispatch dispatch, QObject* parent)
    : QObject(parent)
{
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    const auto name = endpoint(directory);
    // The launcher holds its profile lock while listening or removing an abandoned socket.
    if (!server_.listen(name)) {
        QLocalSocket probe;
        probe.connectToServer(name);
        if (!probe.waitForConnected(150)) {
            QLocalServer::removeServer(name);
            server_.listen(name);
        }
    }
    connect(&server_, &QLocalServer::newConnection, this, [this, dispatch] {
        while (auto* socket = server_.nextPendingConnection()) {
            socket->setReadBufferSize(8192);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            const auto respond = [socket, dispatch] {
                if (!socket->canReadLine()) {
                    if (socket->bytesAvailable() >= 8192)
                        socket->disconnectFromServer();
                    return;
                }
                QJsonObject envelope;
                try {
                    const auto request = QJsonDocument::fromJson(socket->readLine(8192));
                    if (!request.isObject())
                        throw std::runtime_error("Expected a JSON object.");
                    envelope = {{"ok", true}, {"result", dispatch(request.object()).value("result")}};
                } catch (const std::exception& error) {
                    envelope = {{"ok", false}, {"error", QString::fromUtf8(error.what())}};
                }
                socket->write(QJsonDocument(envelope).toJson(QJsonDocument::Compact) + '\n');
                socket->disconnectFromServer();
            };
            connect(socket, &QLocalSocket::readyRead, socket, respond);
            QTimer::singleShot(5000, socket, [socket] { socket->disconnectFromServer(); });
            respond();
        }
    });
}

bool Bridge::listening() const
{
    return server_.isListening();
}

QJsonObject callAgent(const QString& directory, const QJsonObject& request)
{
    QLocalSocket socket;
    socket.connectToServer(endpoint(directory));
    if (!socket.waitForConnected(1500))
        throw std::runtime_error("Open the AnyKyty launcher with the same data directory.");
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket.flush();
    while (!socket.canReadLine()) {
        if (!socket.waitForReadyRead(5000) && !socket.canReadLine())
            throw std::runtime_error("The launcher did not respond.");
    }
    return QJsonDocument::fromJson(socket.readLine()).object();
}

} // namespace launcher
