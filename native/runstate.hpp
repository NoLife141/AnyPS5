#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>

namespace launcher {

inline constexpr int runSchema = 1;
inline constexpr qint64 freshMs = 10000;

struct RunStep
{
    QString id;
    QString title;
    QString state = QStringLiteral("pending");
    QString detail;
    qint64 startedAt = 0;
    qint64 finishedAt = 0;
    qint64 elapsedMs = 0;
    QString logFile;
};

struct RunProgress
{
    qint64 done = 0;
    qint64 total = 0;
    QString unit;
    qint64 etaSeconds = -1;
    bool valid() const { return total > 0; }
};

struct RunStatus
{
    int schema = runSchema;
    QString stem;
    QString stamp;
    QString store;
    QString game;
    QString title;
    QString version;
    QString runner;
    qint64 pid = 0;
    qint64 startedAt = 0;
    qint64 updatedAt = 0;
    bool cpuOnly = false;
    int current = -1;
    QList<RunStep> steps;
    RunProgress progress;
    RunProgress resume;
    QString result;
    QString message;
    qint64 finishedAt = 0;
    QString file;

    qint64 totalMs() const;
    int firstOpen() const;
    QJsonObject toJson() const;
    static RunStatus fromJson(const QJsonObject& value);
};

enum class RunKind { Active, Stalled, Interrupted, Ended };

QString stateRoot();
QString statusPath(const QString& stem);
QString logFolder(const QString& stem);
QString logPath(const QString& stem, int index, const QString& id);
QString lockPath(const QString& stem);
bool writeStatus(const RunStatus& status);
bool readStatus(const QString& path, RunStatus* status);
QList<RunStatus> readStatuses();
bool processAlive(qint64 pid);
RunKind classify(const RunStatus& status, qint64 now = 0);
QString kindText(const RunStatus& status, RunKind kind);
bool stopRun(const RunStatus& status);

class RunLock
{
public:
    RunLock();
    ~RunLock();
    RunLock(const RunLock&) = delete;
    RunLock& operator=(const RunLock&) = delete;
    bool acquire(const QString& stem, QString* message);
    void release();
    bool held() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace launcher
