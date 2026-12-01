#pragma once

#include "core.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QThread>

#include <functional>
#include <optional>

namespace launcher {

struct JobResult
{
    int code = 0;
    bool crashed = false;
};

class Jobs : public QObject
{
public:
    using Done = std::function<void(JobResult)>;
    using Task = std::function<void(const Write&)>;

    explicit Jobs(const QString& directory, QObject* parent);
    bool busy() const;
    bool childRunning() const;
    qint64 pid() const;
    void start(QString label, QString kind, QString gameId, const Command& command, Done done = {});
    void work(QString label, QString kind, QString gameId, Task task, Done done = {});
    void publish(const QString& message);
    void closeGame();
    void forceStop();
    QJsonObject status() const;

    std::function<void()> changed;
    Write line;
    QString label;
    QString kind;
    QString gameId;
    QString logPath;
    QString logsDirectory;
    QStringList tail;
    std::optional<JobResult> lastResult;

private:
    void begin(QString label, QString kind, QString gameId, Done done);
    void drain(QByteArray& buffer, const QByteArray& incoming, bool final = false);
    void finish(JobResult result);

    QFile log_;
    QPointer<QProcess> process_;
    QPointer<QThread> thread_;
    Done done_;
    QByteArray stdout_;
    QByteArray stderr_;
};

} // namespace launcher
