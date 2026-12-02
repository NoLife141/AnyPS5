#pragma once

#include "runstate.hpp"

#include <QFileSystemWatcher>
#include <QList>
#include <QObject>
#include <QTimer>

#include <functional>

namespace launcher {

class Follower : public QObject
{
public:
    explicit Follower(QObject* parent = nullptr);

    void refresh();
    const QList<RunStatus>& runs() const;
    const RunStatus* active() const;
    const RunStatus* find(const QString& stem) const;
    RunKind kind(const RunStatus& run) const;

    std::function<void()> changed;

private:
    QFileSystemWatcher watcher_;
    QTimer timer_;
    QList<RunStatus> runs_;
    QList<RunKind> kinds_;
    qint64 own_ = 0;
    QByteArray fingerprint_;
};

} // namespace launcher
