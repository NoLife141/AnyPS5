#include "jobs.hpp"

#include <QDateTime>
#include <QDir>
#include <QMetaObject>

#include <memory>
#include <stdexcept>
#include <utility>

namespace launcher {

Jobs::Jobs(const QString& directory, QObject* parent)
    : QObject(parent), logsDirectory(QDir(directory).filePath("logs"))
{
    if (!QDir().mkpath(logsDirectory))
        throw std::runtime_error("Cannot create the launcher log directory.");
}

bool Jobs::busy() const { return process_ || thread_; }
bool Jobs::childRunning() const { return process_ != nullptr; }
qint64 Jobs::pid() const { return process_ ? process_->processId() : 0; }

void Jobs::begin(QString name, QString type, QString game, Done callback)
{
    if (busy() || log_.isOpen())
        throw std::runtime_error("Wait for the current job to finish.");
    label = std::move(name);
    kind = std::move(type);
    gameId = std::move(game);
    const auto stamp = QDateTime::currentDateTime().toString("yyyyMMdd-HHmmsszzz");
    const auto key = gameId.isEmpty() ? QString() : "-" + gameId;
    logPath = QDir(logsDirectory).filePath(stamp + "-" + kind + key + "-" + newId().left(8) + ".log");
    log_.setFileName(logPath);
    if (!log_.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        throw std::runtime_error(log_.errorString().toUtf8().constData());
    tail.clear();
    lastResult.reset();
    done_ = std::move(callback);
    stdout_.clear();
    stderr_.clear();
    publish(label);
}

void Jobs::publish(const QString& message)
{
    if (log_.isOpen()) {
        log_.write(message.toUtf8() + '\n');
        log_.flush();
    }
    const auto bounded = message.right(8192);
    tail.append(bounded);
    if (tail.size() > 1500)
        tail.removeFirst();
    if (line)
        line(bounded);
}

void Jobs::drain(QByteArray& buffer, const QByteArray& incoming, bool final)
{
    buffer.append(incoming);
    qsizetype start = 0;
    while (true) {
        const auto end = buffer.indexOf('\n', start);
        if (end < 0)
            break;
        auto entry = buffer.sliced(start, end - start);
        if (entry.endsWith('\r'))
            entry.chop(1);
        publish(QString::fromUtf8(entry));
        start = end + 1;
    }
    buffer.remove(0, start);
    if ((final || buffer.size() > 65536) && !buffer.isEmpty()) {
        publish(QString::fromUtf8(buffer));
        buffer.clear();
    }
}

void Jobs::start(QString name, QString type, QString game, const Command& command, Done callback)
{
    begin(std::move(name), std::move(type), std::move(game), std::move(callback));
    auto* process = new QProcess(this);
    process_ = process;
    process->setWorkingDirectory(command.directory);
    process->setProcessEnvironment(command.environment);
    process->setStandardInputFile(QProcess::nullDevice());
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        drain(stdout_, process->readAllStandardOutput());
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
        drain(stderr_, process->readAllStandardError());
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && process_ == process) {
            publish(process->errorString());
            process_ = nullptr;
            process->deleteLater();
            finish({1, false});
        }
    });
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus exit) {
        if (process_ != process)
            return;
        drain(stdout_, process->readAllStandardOutput(), true);
        drain(stderr_, process->readAllStandardError(), true);
        process_ = nullptr;
        process->deleteLater();
        finish({code, exit == QProcess::CrashExit});
    });
    process->start(command.program, command.arguments);
    if (changed)
        changed();
}

void Jobs::work(QString name, QString type, QString game, Task task, Done callback)
{
    begin(std::move(name), std::move(type), std::move(game), std::move(callback));
    auto result = std::make_shared<JobResult>();
    auto* thread = QThread::create([this, task = std::move(task), result] {
        const auto write = [this](const QString& text) {
            QMetaObject::invokeMethod(this, [this, text] { publish(text); }, Qt::QueuedConnection);
        };
        try {
            task(write);
        } catch (const std::exception& error) {
            write(QString::fromUtf8(error.what()));
            result->code = 1;
        }
    });
    thread->setParent(this);
    thread_ = thread;
    connect(thread, &QThread::finished, this, [this, thread, result] {
        thread_ = nullptr;
        thread->deleteLater();
        finish(*result);
    });
    thread->start();
    if (changed)
        changed();
}

void Jobs::finish(JobResult result)
{
    lastResult = result;
    publish((result.crashed ? QStringLiteral("Process crashed (%1).") : QStringLiteral("Exited with code %1.")).arg(result.code));
    log_.close();
    auto callback = std::exchange(done_, {});
    if (changed)
        changed();
    if (callback)
        callback(result);
}

void Jobs::closeGame()
{
    if (kind != "play" || !process_)
        throw std::runtime_error("There is no running game to close.");
    process_->terminate();
}

void Jobs::forceStop()
{
    if (!process_)
        throw std::runtime_error("There is no running process to stop.");
    process_->kill();
}

QJsonObject Jobs::status() const
{
    const auto optionalText = [](const QString& text) {
        return text.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text);
    };
    return {{"busy", busy()}, {"game_id", optionalText(gameId)}, {"job", optionalText(kind)},
            {"name", optionalText(label)}, {"pid", pid() ? QJsonValue(pid()) : QJsonValue(QJsonValue::Null)},
            {"log", optionalText(logPath)}, {"exit_code", lastResult ? QJsonValue(lastResult->code) : QJsonValue(QJsonValue::Null)},
            {"crashed", lastResult && lastResult->crashed}};
}

} // namespace launcher
