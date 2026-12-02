#include "follow.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>

namespace launcher {

Follower::Follower(QObject* parent) : QObject(parent), own_(QCoreApplication::applicationPid())
{
    QDir().mkpath(stateRoot());
    watcher_.addPath(stateRoot());
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { refresh(); });
    connect(&timer_, &QTimer::timeout, this, [this] { refresh(); });
    timer_.start(1000);
    refresh();
}

void Follower::refresh()
{
    if (!watcher_.directories().contains(stateRoot()) && QDir(stateRoot()).exists())
        watcher_.addPath(stateRoot());
    auto read = readStatuses();
    QList<RunStatus> others;
    QList<RunKind> kinds;
    QByteArray print;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto& run : read) {
        if (run.pid == own_ && run.result.isEmpty())
            continue;
        const auto kind = classify(run, now);
        print += run.stem.toUtf8() + '\0' + QByteArray::number(run.updatedAt) + '\0' + QByteArray::number(int(kind)) + '\0';
        kinds.append(kind);
        others.append(std::move(run));
    }
    const bool different = print != fingerprint_;
    fingerprint_ = print;
    runs_ = std::move(others);
    kinds_ = std::move(kinds);
    if (different && changed)
        changed();
}

const QList<RunStatus>& Follower::runs() const
{
    return runs_;
}

const RunStatus* Follower::active() const
{
    for (int i = 0; i < runs_.size(); ++i)
        if (kinds_[i] == RunKind::Active)
            return &runs_[i];
    return nullptr;
}

const RunStatus* Follower::find(const QString& stem) const
{
    for (const auto& run : runs_)
        if (run.stem == stem)
            return &run;
    return nullptr;
}

RunKind Follower::kind(const RunStatus& run) const
{
    for (int i = 0; i < runs_.size(); ++i)
        if (&runs_[i] == &run)
            return kinds_[i];
    return classify(run);
}

} // namespace launcher
