#pragma once

#include "core.hpp"
#include "runstate.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <functional>
#include <stdexcept>

namespace launcher {

enum class StepState { Pending, Running, Done, Failed, Skipped };

QString stateName(StepState state);

class RunRefused : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

struct Step
{
    QString id;
    QString title;
    StepState state = StepState::Pending;
    QString detail;
    qint64 elapsedMs = 0;
    qint64 startedAt = 0;
    qint64 finishedAt = 0;
    StepState seen = StepState::Pending;
    QStringList log;
};

struct PrecookSetup
{
    QString checkout;
    QString build;
    QString store;
    QString game;
    QString executable;
    QString assets;
    QString bundle;
    QString title;
    QString version;
    QString python = QStringLiteral("python3");
    QString runner = QStringLiteral("launcher");
    int seconds = 28800;
    bool cpuOnly = false;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
};

PrecookSetup precookSetup(const Game& game, const Runtime& runtime);
QString precookProblem(const PrecookSetup& setup);
QString checkoutOfBuild(const QString& build);
QString findGameExecutable(const QString& folder);

namespace precook {

inline constexpr int lastStep = 8;
inline constexpr int lastCpuStep = 3;
inline constexpr int crashLimit = 16;

QList<Step> steps();
QString stem(const PrecookSetup& setup);
QString toolDirectory(const PrecookSetup& setup);
QString tool(const PrecookSetup& setup);
QString inventory(const PrecookSetup& setup);
QString work(const PrecookSetup& setup, const QString& stamp);
QString gameCache(const PrecookSetup& setup);
QString stateFile(const PrecookSetup& setup);
QString readStamp(const QString& build);
bool toolCurrent(const PrecookSetup& setup);
qint64 memoryCeilingGiB();

Command buildTool(const PrecookSetup& setup);
Command stampCommand(const PrecookSetup& setup);
Command inventoryCommand(const PrecookSetup& setup);
Command computeCommand(const PrecookSetup& setup);
Command graphicsCommand(const PrecookSetup& setup, const QString& output);
Command storeCommand(const PrecookSetup& setup, const QStringList& arguments);
Command precookCommand(const PrecookSetup& setup, const QString& stamp, const QString& signature,
                       const QProcessEnvironment& environment);
Command auditCommand(const PrecookSetup& setup, const QString& log);
QProcessEnvironment driverEnvironment(const QProcessEnvironment& base, const QString& script, bool keepDisplay);
QString crashedShader(const QString& output);

} // namespace precook

class Precook : public QObject
{
public:
    explicit Precook(PrecookSetup setup, QObject* parent = nullptr);
    ~Precook() override;

    void start();
    void checkSession(const QString& log, bool failed);
    void stop();
    bool running() const;
    bool stopping() const;
    const QList<Step>& steps() const;
    const PrecookSetup& setup() const;
    QString stamp() const;
    QString stem() const;
    qint64 totalMs() const;
    int current() const;
    RunStatus status() const;
    QProcessEnvironment playEnvironment(const QProcessEnvironment& base) const;
    bool auditPending() const;
    QString playStamp() const;
    bool takeProgress(const QString& row);

    std::function<void()> changed;
    std::function<void(int, const QString&)> line;
    std::function<void(bool)> finished;

private:
    using Handler = std::function<void(int code, bool crashed, const QString& output)>;

    void load();
    void save();
    void claim();
    void refreshTimes() const;
    void writeRun() const;
    void writeLog(int index, const QString& text);
    void restartLog(int index);
    void keepProgress(int index);
    void reset(bool session);
    void enter(int index);
    void complete(int index, StepState state, const QString& detail);
    void fail(int index, const QString& message);
    void pause(int index, const QString& message);
    void finish(bool ok);
    void publish(int index, const QString& text);
    void run(const Command& command, Handler handler, const QString& tee = {});
    void drain(bool final);
    void tick();

    void stepTool();
    void stepStem();
    void stepCollect();
    void collectCompute();
    void collectGraphics();
    void stepStore();
    void stepPrecook();
    void precookDriver();
    void precookRun();
    void stepRecover(const QString& shader);
    void stepKeep();
    void stepStart();
    void stepCheck();
    void sessionMerge();

    PrecookSetup setup_;
    mutable QList<Step> steps_;
    QJsonObject state_;
    QString stamp_;
    QString signature_;
    QString sessionLog_;
    QString recoverDetail_;
    bool sessionFailed_ = false;
    bool session_ = false;
    QProcessEnvironment cookEnvironment_;
    QPointer<QProcess> process_;
    QFile tee_;
    QByteArray buffer_;
    QString output_;
    Handler handler_;
    QElapsedTimer stepClock_;
    QElapsedTimer totalClock_;
    qint64 stepBase_ = 0;
    qint64 totalMs_ = 0;
    int current_ = -1;
    int crashes_ = 0;
    bool stopping_ = false;
    bool active_ = false;
    bool collected_ = false;
    RunLock lock_;
    RunProgress progress_;
    RunProgress resume_;
    QString resumeStamp_;
    QList<QPair<qint64, qint64>> samples_;
    qint64 known_ = 0;
    QString outcome_;
    QString outcomeMessage_;
    qint64 startedAt_ = 0;
    QFile logFile_;
    int logIndex_ = -1;
};

} // namespace launcher
