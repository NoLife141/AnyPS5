#include "follow.hpp"
#include "precook.hpp"
#include "shader_summary.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <functional>
#include <memory>

using namespace launcher;

namespace {

void writeFile(const QString& path, const QByteArray& data, bool executable = false)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(data);
    file.close();
    if (executable)
        file.setPermissions(file.permissions() | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeUser);
}

QList<QJsonObject> calls(const QString& state, const QString& name = {})
{
    QList<QJsonObject> result;
    QFile file(QDir(state).filePath("calls.jsonl"));
    if (!file.open(QIODevice::ReadOnly))
        return result;
    for (const auto& row : file.readAll().split('\n')) {
        const auto entry = QJsonDocument::fromJson(row).object();
        if (!entry.isEmpty() && (name.isEmpty() || entry.value("name").toString() == name))
            result.append(entry);
    }
    return result;
}

QStringList argv(const QJsonObject& call)
{
    QStringList result;
    for (const auto& value : call.value("argv").toArray())
        result.append(value.toString());
    return result;
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool waitFor(const std::function<bool()>& condition, int ms = 60000)
{
    QElapsedTimer clock;
    clock.start();
    while (!condition()) {
        if (clock.elapsed() > ms)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
    }
    return true;
}

} // namespace

class PrecookTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir root_;
    QString checkout_;
    QString build_;
    QString state_;
    QString bin_;
    QString python_;

    PrecookSetup setup(const QString& name, bool bundle = true)
    {
        PrecookSetup result;
        result.checkout = checkout_;
        result.build = build_;
        result.game = root_.filePath(name + "/game");
        result.store = root_.filePath(name + "/store");
        result.executable = QDir(result.game).filePath("title.elf");
        result.assets = QDir(result.game).filePath("app0");
        result.bundle = bundle ? QDir(result.assets).filePath("effects.bundle") : QString();
        result.title = "ABCD10000";
        result.version = "01.000.000";
        writeFile(result.executable, "\x7f" "ELF fake", true);
        writeFile(QDir(result.assets).filePath("effects.bundle"), "bundle");
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PATH", bin_ + QDir::listSeparator() + environment.value("PATH"));
        environment.insert("FAKE_STATE", state_);
        environment.insert("DISPLAY", ":42");
        environment.insert("WAYLAND_DISPLAY", "wayland-test");
        environment.insert("KYTY_NATIVE_RT", "1");
        result.environment = environment;
        return result;
    }

    bool runToEnd(Precook& runner, bool* ok = nullptr)
    {
        bool done = false;
        runner.finished = [&](bool result) {
            done = true;
            if (ok)
                *ok = result;
            if (!result && qEnvironmentVariableIsSet("PRECOOK_TEST_VERBOSE"))
                for (const auto& step : runner.steps())
                    qWarning().noquote() << step.title << stateName(step.state) << step.detail << "\n  " << step.log.join("\n  ");
        };
        return waitFor([&] { return done; });
    }

    void clearState()
    {
        QDir(state_).removeRecursively();
        QDir().mkpath(state_);
    }

    void flag(const QString& name, const QByteArray& value = "1")
    {
        writeFile(QDir(state_).filePath(name), value);
    }

private slots:
    QProcessEnvironment agentEnvironment() const
    {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PATH", bin_ + QDir::listSeparator() + environment.value("PATH"));
        environment.insert("FAKE_STATE", state_);
        environment.insert("XDG_STATE_HOME", root_.filePath("xdg"));
        environment.insert("DISPLAY", ":42");
        environment.insert("WAYLAND_DISPLAY", "wayland-test");
        return environment;
    }

    QStringList agentCook(const PrecookSetup& s, const QStringList& extra = {}) const
    {
        QStringList arguments{"cook", "--build", s.build, "--game", s.game, "--app0", s.assets, "--store", s.store,
                              "--executable", s.executable, "--title", s.title, "--version", s.version, "--no-log"};
        return arguments + extra;
    }

    std::unique_ptr<QProcess> startAgent(const QStringList& arguments) const
    {
        auto agent = std::make_unique<QProcess>();
        agent->setProcessEnvironment(agentEnvironment());
        agent->setProgram(qEnvironmentVariable("PRECOOK_AGENT"));
        agent->setArguments(arguments);
        agent->start();
        return agent;
    }

    bool finishAgent(QProcess& agent, int ms = 60000)
    {
        return waitFor([&] { return agent.state() == QProcess::NotRunning; }, ms);
    }

    RunStatus sampleRun(const QString& stem, qint64 pid, qint64 updated) const
    {
        RunStatus run;
        run.stem = stem;
        run.stamp = "0x00000000000abcde";
        run.store = root_.filePath("sample-store");
        run.runner = "agent";
        run.pid = pid;
        run.startedAt = updated - 60000;
        run.updatedAt = updated;
        run.current = 4;
        for (const auto& step : precook::steps()) {
            RunStep row;
            row.id = step.id;
            row.title = step.title;
            run.steps.append(row);
        }
        for (int i = 0; i < 4; ++i)
            run.steps[i].state = "done";
        run.steps[4].state = "running";
        return run;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(root_.isValid());
        qputenv("XDG_STATE_HOME", root_.filePath("xdg").toUtf8());
        const auto fake = qEnvironmentVariable("PRECOOK_FAKE");
        QVERIFY2(QFileInfo(fake).isFile(), "PRECOOK_FAKE must name tests/fake_tool.py");
        python_ = QStandardPaths::findExecutable("python3");
        QVERIFY(!python_.isEmpty());
        QFile source(fake);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const auto script = source.readAll();
        const auto python = ("#!" + python_ + "\n").toUtf8() + script;
        checkout_ = root_.filePath("anykyty");
        build_ = QDir(checkout_).filePath("build");
        state_ = root_.filePath("state");
        bin_ = root_.filePath("bin");
        const auto tools = QDir(checkout_).filePath("tools/precache");
        writeFile(QDir(tools).filePath("precache"), python, true);
        writeFile(QDir(tools).filePath("cache_store.py"), python, true);
        writeFile(QDir(tools).filePath("crash_gdb.py"), "");
        writeFile(QDir(tools).filePath(".fake/build-precache"), python, true);
        writeFile(QDir(tools).filePath("build-precache"),
                  "#!/bin/bash\nexec python3 \"$(dirname \"$0\")/.fake/build-precache\" \"$@\"\n", true);
        for (const auto* name : {"Precache.cpp", "ComputeRecipe.cpp", "ComputePrepare.cpp"})
            writeFile(QDir(tools).filePath(name), "");
        writeFile(QDir(checkout_).filePath("tools/kyty_precook_audit.py"), python, true);
        writeFile(QDir(build_).filePath("CMakeCache.txt"), ("CMAKE_HOME_DIRECTORY:INTERNAL=" + checkout_ + "\n").toUtf8());
        writeFile(QDir(build_).filePath("core/kyty/generated/kytyShaderStoreStamp.h"),
                  "#define KYTY_SHADER_STORE_STAMP 0xABCDE\n");
        for (const auto* name : {"core/kyty/libkyty_gpu.a", "core/libs/libs/unpatched/libc.prx",
                                 "core/libs/libs/unpatched/libkernel.prx"})
            writeFile(QDir(build_).filePath(name), "");
        writeFile(QDir(bin_).filePath("gdb"), python, true);
        writeFile(QDir(bin_).filePath("systemd-run"), python, true);
        clearState();
    }

    void commandLines()
    {
        auto s = setup("commands");
        QCOMPARE(precook::stem(s), QString("ABCD10000_01.000.000"));
        auto noVersion = s;
        noVersion.version.clear();
        QCOMPARE(precook::stem(noVersion), QString("ABCD10000"));
        QCOMPARE(precook::readStamp(build_), QString("0x00000000000abcde"));
        QCOMPARE(checkoutOfBuild(build_), checkout_);
        QCOMPARE(precookProblem(s), QString());

        const auto tools = QDir(checkout_).filePath("tools/precache");
        const auto tool = QDir(s.store).filePath("precache-tool/kyty_precache");
        const auto built = precook::buildTool(s);
        QCOMPARE(built.program, QString("nice"));
        QCOMPARE(built.arguments, (QStringList{"-n", "10", "bash", tools + "/build-precache", build_, s.store + "/precache-tool"}));

        const auto scan = precook::inventoryCommand(s);
        QCOMPARE(scan.arguments, (QStringList{"-n", "10", "python3", tools + "/precache", "--binary", tool, "inventory", s.assets,
                                              s.store + "/inventory", "--auto-bindings", s.executable, "--program-recipes",
                                              "--graphics-bundle", s.bundle}));
        auto bare = s;
        bare.bundle.clear();
        QVERIFY(!precook::inventoryCommand(bare).arguments.contains("--graphics-bundle"));

        QCOMPARE(precook::computeCommand(s).arguments.mid(6),
                 (QStringList{"prepare", s.store + "/inventory/shaders.code", s.store + "/inventory/compute-recipes.txt"}));
        QCOMPARE(precook::graphicsCommand(s, "/out/graphics-1").arguments.mid(6),
                 (QStringList{"prepare-graphics", s.store + "/inventory/shaders.code", "/out/graphics-1",
                              "--effects", s.store + "/inventory/graphics-code.kpm",
                              "--effects", s.store + "/inventory/graphics-effects.kpm"}));
        QCOMPARE(precook::storeCommand(s, {"status"}).arguments,
                 (QStringList{tools + "/cache_store.py", "--root", s.store, "--stem", "ABCD10000_01.000.000", "status"}));

        const auto script = QString("unset DISPLAY XAUTHORITY\nexport __GL_SHADER_DISK_CACHE=1\n"
                                    "export __GL_SHADER_DISK_CACHE_PATH='/store with space/nvcache'\n"
                                    "export __GL_SHADER_DISK_CACHE_APP_NAME=ABCD10000\n");
        const auto env = precook::driverEnvironment(s.environment, script, false);
        QVERIFY(!env.contains("DISPLAY"));
        QCOMPARE(env.value("__GL_SHADER_DISK_CACHE_PATH"), QString("/store with space/nvcache"));
        QCOMPARE(env.value("__GL_SHADER_DISK_CACHE_APP_NAME"), QString("ABCD10000"));
        QCOMPARE(env.value("KYTY_RT_STATS"), QString("0"));
        QCOMPARE(env.value("KYTY_NATIVE_RT"), QString("1"));
        QCOMPARE(precook::driverEnvironment(s.environment, script, true).value("DISPLAY"), QString(":42"));

        const auto cook = precook::precookCommand(s, "0x00000000000abcde", "dev-1", env);
        QCOMPARE(cook.program, QString("systemd-run"));
        const auto ceiling = QString("MemoryMax=%1G").arg(precook::memoryCeilingGiB());
        QCOMPARE(cook.arguments, (QStringList{"--user", "--scope", "--quiet", "-p", ceiling, "-p", "MemorySwapMax=0", "--",
                                              "nice", "-n", "10", "gdb", "-q", "-nx", "-batch", "-x", tools + "/crash_gdb.py", "--args",
                                              tool, s.store + "/work-0x00000000000abcde", "ABCD10000", "01.000.000", "28800",
                                              "--compute-binaries", "--binary-index", "--expected-device", "dev-1"}));
        QCOMPARE(cook.directory, s.store + "/work-0x00000000000abcde");
        QVERIFY(precook::memoryCeilingGiB() >= 16 && precook::memoryCeilingGiB() <= 32);

        auto plain = env;
        plain.insert("PATH", "/nonexistent");
        const auto direct = precook::precookCommand(s, "0x00000000000abcde", {}, plain);
        QCOMPARE(direct.program, QString("nice"));
        QVERIFY(!direct.arguments.contains("gdb"));
        QVERIFY(!direct.arguments.contains("--expected-device"));

        QCOMPARE(precook::auditCommand(s, "/logs/run.log").arguments,
                 (QStringList{checkout_ + "/tools/kyty_precook_audit.py", "/logs/run.log", "--require-zero"}));
        QCOMPARE(precook::crashedShader("x\n[precook-crash] signal=SIGSEGV kind=graphics hash=00000000deadbeef thread=a frame=b stages=vs:1\n"),
                 QString("00000000deadbeef"));
        QCOMPARE(precook::crashedShader("[precook-crash] signal=SIGSEGV kind=unknown thread=a"), QString());
    }

    void linkedDataFolder()
    {
        const auto source = root_.filePath("linked/source");
        const auto game = root_.filePath("linked/game");
        writeFile(QDir(source).filePath("data.pak"), "data");
        writeFile(QDir(source).filePath("sce_sys/param.json"), "{}");
        writeFile(QDir(source).filePath("effects.bundle"), "bundle");
        writeFile(QDir(game).filePath("title.elf"), "\x7f" "ELF", true);
        QDir().mkpath(QDir(game).filePath("app0/sce_sys"));
        QVERIFY(QFile::link(QDir(source).filePath("data.pak"), QDir(game).filePath("app0/data.pak")));
        QVERIFY(QFile::link(QDir(source).filePath("effects.bundle"), QDir(game).filePath("app0/effects.bundle")));
        Game entry;
        entry.directory = game;
        entry.executable = QDir(game).filePath("title.elf");
        entry.titleId = "ABCD10000";
        Runtime runtime;
        runtime.buildDir = build_;
        auto found = precookSetup(entry, runtime);
        QCOMPARE(found.assets, source);
        QVERIFY(found.bundle.isEmpty());
        entry.effectBundle = QDir(source).filePath("effects.bundle");
        QCOMPARE(precookSetup(entry, runtime).bundle, QDir(source).filePath("effects.bundle"));
        entry.effectBundle.clear();
        QCOMPARE(found.checkout, checkout_);
        QCOMPARE(found.store, QDir(game).filePath("precook-store"));
        QCOMPARE(findGameExecutable(game), QDir(game).filePath("title.elf"));
        QDir().mkpath(QDir(game).filePath("app0/extra"));
        QCOMPARE(precookSetup(entry, runtime).assets, QDir(game).filePath("app0"));
    }

    void problems()
    {
        auto s = setup("problems");
        s.build = root_.filePath("missing-build");
        QVERIFY(precookProblem(s).contains("build folder"));
        s = setup("problems");
        s.title.clear();
        QVERIFY(precookProblem(s).contains("title ID"));
        s = setup("problems");
        s.executable = root_.filePath("problems/none");
        QVERIFY(precookProblem(s).contains("executable"));
        Precook runner(s);
        bool ok = true;
        runner.start();
        QVERIFY(runToEnd(runner, &ok) || !runner.running());
        QCOMPARE(runner.steps()[0].state, StepState::Failed);
        QVERIFY(runner.steps()[0].detail.contains("Edit game"));
    }

    void fullRunThenSkip()
    {
        clearState();
        const auto s = setup("full");
        {
            Precook runner(s);
            bool ok = false;
            runner.start();
            QVERIFY(runToEnd(runner, &ok));
            QVERIFY(ok);
            const auto& steps = runner.steps();
            for (int i : {0, 1, 2, 3, 4, 6, 7})
                QVERIFY2(steps[i].state == StepState::Done, qPrintable(QString("step %1: %2 %3").arg(i + 1).arg(stateName(steps[i].state), steps[i].detail)));
            QCOMPARE(steps[5].state, StepState::Skipped);
            QCOMPARE(steps[8].state, StepState::Pending);
            QVERIFY(steps[8].detail.contains("Play"));
            QCOMPARE(runner.stamp(), QString("0x00000000000abcde"));
            QVERIFY(runner.auditPending());
            QVERIFY(QFileInfo(QDir(s.store).filePath("work-0x00000000000abcde/precache.log")).isFile());
        }
        QCOMPARE(calls(state_, "build-precache").size(), 1);
        QCOMPARE(calls(state_, "kyty_precache").size(), 1);
        const auto cook = calls(state_, "kyty_precache").front();
        QCOMPARE(cook.value("env").toObject().value("KYTY_RT_STATS").toString(), QString("0"));
        QVERIFY(!cook.value("env").toObject().contains("DISPLAY"));
        QCOMPARE(cook.value("env").toObject().value("__GL_SHADER_DISK_CACHE_APP_NAME").toString(), QString("ABCD10000"));
        QCOMPARE(cook.value("env").toObject().value("KYTY_NATIVE_RT").toString(), QString("1"));
        QCOMPARE(calls(state_, "systemd-run").size(), 1);
        QCOMPARE(calls(state_, "gdb").size(), 1);
        QStringList stores;
        for (const auto& call : calls(state_, "cache_store.py"))
            stores.append(argv(call).mid(4, 1));
        QCOMPARE(stores, (QStringList{"init", "init", "status", "prepare", "driver-cache-env", "import-stamp", "index-binaries",
                                      "status", "prepare"}));
        QList<QJsonObject> inits;
        for (const auto& call : calls(state_, "cache_store.py"))
            if (argv(call).value(4) == "init")
                inits.append(call);
        QCOMPARE(inits.size(), 2);
        QVERIFY(argv(inits[0]).join(' ').endsWith("shaders.compute.kpm"));
        QVERIFY(argv(inits[1]).join(' ').endsWith("shaders.graphics.kpm"));

        clearState();
        Precook again(s);
        bool ok = false;
        again.start();
        QVERIFY(runToEnd(again, &ok));
        QVERIFY(ok);
        const auto& steps = again.steps();
        for (int i : {0, 2, 3, 4, 5, 6, 7})
            QVERIFY2(steps[i].state == StepState::Skipped, qPrintable(QString("step %1: %2").arg(i + 1).arg(stateName(steps[i].state))));
        QCOMPARE(steps[1].state, StepState::Done);
        QVERIFY(calls(state_, "build-precache").isEmpty());
        QVERIFY(calls(state_, "precache").isEmpty());
        QVERIFY(calls(state_, "kyty_precache").isEmpty());
        QVERIFY(calls(state_, "cache_store.py").isEmpty());
    }

    void crashRecovery()
    {
        clearState();
        flag("crash-count", "2");
        flag("crash-hash", "00000000000000ab");
        const auto s = setup("crash");
        Precook runner(s);
        bool ok = false;
        runner.start();
        QVERIFY(runToEnd(runner, &ok));
        QVERIFY(ok);
        QCOMPARE(runner.steps()[4].state, StepState::Done);
        QCOMPARE(runner.steps()[5].state, StepState::Done);
        QVERIFY(runner.steps()[5].detail.contains("Refused 2"));
        QCOMPARE(calls(state_, "kyty_precache").size(), 3);
        QStringList recovery;
        for (const auto& call : calls(state_, "cache_store.py")) {
            const auto words = argv(call);
            if (words.value(4) == "refuse" || words.value(4) == "drop")
                recovery.append(words.mid(4).join(' '));
        }
        const auto cache = s.store + "/work-0x00000000000abcde/_PipelineCache";
        const QString refuse = "refuse 00000000000000ab crashes the driver";
        const QString drop = "drop 00000000000000ab --stamp 0x00000000000abcde --cache " + cache;
        QCOMPARE(recovery, (QStringList{refuse, drop, refuse, drop}));
        int prepares = 0;
        for (const auto& call : calls(state_, "cache_store.py"))
            prepares += argv(call).value(4) == "prepare" && argv(call).value(5) == cache;
        QCOMPARE(prepares, 1);
    }

    void progressCountsQueuedWork()
    {
        PrecookSetup s;
        Precook runner(s);
        const auto row = [](int second, int done, int total, int queued, int running) {
            return QString("precook-progress {\"seconds\":%1,\"compute\":[%2,%3],\"graphics\":[0,0],\"pipelines\":[0,0],\"queued\":%4,\"running\":%5}")
                .arg(second).arg(done).arg(total).arg(queued).arg(running);
        };
        QVERIFY(runner.takeProgress(row(0, 10, 100, 0, 0)));
        QCOMPARE(runner.status().progress.done, qint64(10));
        QCOMPARE(runner.status().progress.total, qint64(100));
        QVERIFY(runner.takeProgress(row(60, 100, 100, 40, 10)));
        QCOMPARE(runner.status().progress.total, qint64(150));
        QCOMPARE(runner.status().progress.done, qint64(100));
        QVERIFY(runner.takeProgress(row(120, 100, 100, 20, 5)));
        QCOMPARE(runner.status().progress.total, qint64(150));
        QCOMPARE(runner.status().progress.done, qint64(125));
        QVERIFY(runner.status().progress.etaSeconds > 0);
        QVERIFY(runner.takeProgress(row(180, 100, 100, 0, 0)));
        QCOMPARE(runner.status().progress.done, runner.status().progress.total);
    }

    void crashWithoutShaderFails()
    {
        clearState();
        flag("crash-count", "1");
        flag("crash-hash", "unknown");
        auto s = setup("crash-unknown");
        Precook runner(s);
        bool ok = true;
        runner.start();
        QVERIFY(runToEnd(runner, &ok));
        QVERIFY(!ok);
        QCOMPARE(runner.steps()[4].state, StepState::Failed);
        QVERIFY(runner.steps()[4].detail.contains("139"));
    }

    void stopAndResume()
    {
        clearState();
        flag("slow");
        const auto s = setup("stop");
        {
            Precook runner(s);
            bool done = false;
            bool ok = true;
            runner.finished = [&](bool result) { done = true; ok = result; };
            runner.start();
            QVERIFY(waitFor([&] { return QFileInfo::exists(QDir(state_).filePath("cooking")); }));
            QCOMPARE(runner.current(), 4);
            QVERIFY(waitFor([&] { return runner.status().progress.done >= 6; }));
            runner.stop();
            QVERIFY(waitFor([&] { return done; }));
            QVERIFY(!ok);
            QVERIFY(QFileInfo::exists(QDir(state_).filePath("stopped")));
            QCOMPARE(runner.steps()[4].state, StepState::Pending);
            QVERIFY(runner.steps()[4].detail.contains("resumes"));
            QCOMPARE(runner.steps()[5].state, StepState::Pending);
            RunStatus written;
            QVERIFY(readStatus(statusPath(runner.stem()), &written));
            QVERIFY(written.resume.valid());
            const auto log = readFile(QDir(s.store).filePath("work-0x00000000000abcde/precache.log"));
            QVERIFY(log.contains("precook-progress "));
            QVERIFY(!withoutProgress(log).contains("precook-progress"));
            QVERIFY(withoutProgress(log).contains("kyty_precache: "));
        }
        QFile::remove(QDir(state_).filePath("slow"));
        QFile::remove(QDir(state_).filePath("calls.jsonl"));
        Precook resumed(s);
        QCOMPARE(resumed.steps()[4].state, StepState::Pending);
        const auto paused = resumed.status();
        QVERIFY(paused.resume.valid());
        QVERIFY(paused.resume.done >= 6);
        QCOMPARE(paused.resume.total, qint64(364));
        SummaryInput input;
        input.run = paused;
        const auto summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Paused);
        QCOMPARE(summary.action, ShaderAction::Resume);
        QVERIFY(summary.percent > 21);
        QCOMPARE(summary.headline, QString("Paused at %1 %. Resume continues where it stopped.").arg(summary.percent));
        QCOMPARE(summary.phases[2].state, PhaseState::Paused);
        QVERIFY(summary.phases[2].detail.startsWith("Paused at "));
        bool ok = false;
        resumed.start();
        QVERIFY(runToEnd(resumed, &ok));
        QVERIFY(ok);
        QCOMPARE(resumed.steps()[4].state, StepState::Done);
        QCOMPARE(resumed.steps()[2].state, StepState::Skipped);
        QVERIFY(!resumed.status().resume.valid());
        QVERIFY(!Precook(s).status().resume.valid());
        QCOMPARE(calls(state_, "kyty_precache").size(), 1);
        for (const auto& call : calls(state_, "cache_store.py"))
            QVERIFY(!(argv(call).value(4) == "prepare" && argv(call).value(5).contains("work-")));
        QVERIFY(QFileInfo(QDir(s.store).filePath("work-0x00000000000abcde/precache.previous.log")).isFile());
    }

    void stopDuringCpuStep()
    {
        clearState();
        flag("inventory-hang");
        const auto s = setup("stop-cpu");
        Precook runner(s);
        bool done = false;
        runner.finished = [&](bool) { done = true; };
        runner.start();
        QVERIFY(waitFor([&] { return !calls(state_, "precache").isEmpty(); }));
        QThread::msleep(300);
        runner.stop();
        QVERIFY(waitFor([&] { return done; }, 20000));
        QCOMPARE(runner.steps()[2].state, StepState::Pending);
        QVERIFY(runner.steps()[2].detail.contains("Stopped"));
        QFile::remove(QDir(state_).filePath("inventory-hang"));
        Precook again(s);
        bool ok = false;
        again.start();
        QVERIFY(runToEnd(again, &ok));
        QVERIFY(ok);
        QCOMPARE(again.steps()[2].state, StepState::Done);
    }

    void timeLimitResumes()
    {
        clearState();
        flag("timeout");
        Precook runner(setup("timeout"));
        bool ok = true;
        runner.start();
        QVERIFY(runToEnd(runner, &ok));
        QVERIFY(!ok);
        QCOMPARE(runner.steps()[4].state, StepState::Pending);
        QVERIFY(runner.steps()[4].detail.contains("124"));
        QCOMPARE(runner.steps()[6].state, StepState::Pending);
    }

    void cpuOnly()
    {
        clearState();
        auto s = setup("cpu", false);
        s.cpuOnly = true;
        Precook runner(s);
        bool ok = false;
        runner.start();
        QVERIFY(runToEnd(runner, &ok));
        QVERIFY(ok);
        for (int i = 0; i < 4; ++i)
            QCOMPARE(runner.steps()[i].state, StepState::Done);
        for (int i = 4; i < 9; ++i) {
            QCOMPARE(runner.steps()[i].state, StepState::Pending);
            QVERIFY(runner.steps()[i].detail.contains("CPU steps only"));
        }
        QVERIFY(runner.steps()[2].detail.contains("no effect bundle"));
        QVERIFY(calls(state_, "kyty_precache").isEmpty());
        QVERIFY(calls(state_, "gdb").isEmpty());
        QVERIFY(calls(state_, "systemd-run").isEmpty());
        QCOMPARE(calls(state_, "precache").size(), 2);
    }

    void sessionCheck()
    {
        clearState();
        const auto s = setup("session");
        {
            Precook runner(s);
            runner.start();
            QVERIFY(runToEnd(runner));
        }
        Precook player(s);
        QVERIFY(player.auditPending());
        auto base = s.environment;
        const auto play = player.playEnvironment(base);
        QCOMPARE(play.value("KYTY_PIPELINE_COMPILE_AUDIT"), QString("1"));
        QCOMPARE(play.value("KYTY_SHADER_VARIANT_LOG"), QString("1"));
        QCOMPARE(play.value("KYTY_RT_STATS"), QString("0"));
        QVERIFY(!play.contains("DISPLAY"));
        base.remove("WAYLAND_DISPLAY");
        QCOMPARE(player.playEnvironment(base).value("DISPLAY"), QString(":42"));

        const auto bad = root_.filePath("session/bad.log");
        writeFile(bad, "[kyty-startup] first_draw monotonic_ns=5\n[kyty-driver-pipeline] kind=compute event=compile_required\n"
                       "[kyty-variant] build x @9\n[kyty-pipeline-compile-summary] scope=session kind=compute calls=1\n");
        bool ok = true;
        player.checkSession(bad, false);
        QVERIFY(runToEnd(player, &ok));
        QVERIFY(!ok);
        QCOMPARE(player.steps()[7].state, StepState::Done);
        QCOMPARE(player.steps()[8].state, StepState::Failed);
        QVERIFY(player.steps()[8].detail.contains("1 pipeline compilation(s), 1 shader translation(s)"));
        QVERIFY(player.steps()[8].log.join('\n').contains("scope=session"));
        QVERIFY(!player.auditPending());
        const auto merges = calls(state_, "cache_store.py");
        QCOMPARE(argv(merges.back()).mid(4), (QStringList{"merge", s.game + "/_PipelineCache", "--stamp", "0x00000000000abcde"}));

        Precook second(s);
        const auto good = root_.filePath("session/good.log");
        writeFile(good, "[kyty-startup] first_draw monotonic_ns=5\n");
        second.checkSession(good, true);
        QVERIFY(runToEnd(second, &ok));
        QVERIFY(ok);
        QCOMPARE(second.steps()[8].state, StepState::Skipped);
        QVERIFY(argv(calls(state_, "cache_store.py").back()).contains("--recover"));
        QVERIFY(!second.playEnvironment(s.environment).contains("KYTY_PIPELINE_COMPILE_AUDIT"));
    }

    void agentRunIsFollowed()
    {
        QVERIFY2(QFileInfo(qEnvironmentVariable("PRECOOK_AGENT")).isFile(), "PRECOOK_AGENT must name anykyty-agent");
        clearState();
        flag("slow");
        const auto s = setup("follow", false);
        Follower follower;
        auto agent = startAgent(agentCook(s));
        RunStatus seen;
        qint64 reads = 0;
        qint64 corrupt = 0;
        QList<qint64> updates;
        bool progress = false;
        bool logged = false;
        const auto path = statusPath(precook::stem(s));
        QVERIFY(waitFor([&] {
            follower.refresh();
            RunStatus raw;
            if (QFileInfo::exists(path)) {
                corrupt += !readStatus(path, &raw);
                ++reads;
            }
            const auto* run = follower.active();
            if (!run)
                return false;
            seen = *run;
            if (updates.isEmpty() || updates.last() != run->updatedAt)
                updates.append(run->updatedAt);
            progress = run->progress.valid() && run->progress.done > 0;
            const auto& log = run->steps.value(4).logFile;
            logged = !log.isEmpty() && QString::fromUtf8(readFile(log)).contains("kyty_precache:");
            return run->steps.value(4).state == "running" && progress && logged && updates.size() >= 4;
        }));
        QVERIFY(reads > 0);
        QCOMPARE(corrupt, qint64(0));
        QCOMPARE(seen.schema, 1);
        QCOMPARE(seen.stem, precook::stem(s));
        QCOMPARE(seen.stamp, QString("0x00000000000abcde"));
        QCOMPARE(seen.store, s.store);
        QCOMPARE(seen.pid, agent->processId());
        QCOMPARE(seen.runner, QString("agent"));
        QVERIFY(seen.startedAt > 0);
        QCOMPARE(follower.kind(seen), RunKind::Active);
        QCOMPARE(kindText(seen, RunKind::Active), QString("running"));
        for (int i : {0, 1, 2, 3})
            QVERIFY2(seen.steps[i].state == "done" || seen.steps[i].state == "skipped", qPrintable(QString("step %1: %2").arg(i + 1).arg(seen.steps[i].state)));
        QVERIFY(seen.steps[0].startedAt > 0 && seen.steps[0].finishedAt >= seen.steps[0].startedAt);
        QVERIFY(seen.steps[4].startedAt >= seen.steps[3].finishedAt);
        QCOMPARE(seen.steps[4].finishedAt, qint64(0));
        QCOMPARE(seen.steps[5].state, QString("pending"));
        QCOMPARE(seen.progress.unit, QString("modules and pipelines"));
        QVERIFY(seen.progress.total >= seen.progress.done);
        qint64 widest = 0;
        for (int i = 1; i < updates.size(); ++i)
            widest = std::max(widest, updates[i] - updates[i - 1]);
        QVERIFY2(widest <= 2100, qPrintable(QString("status written every %1 ms at most").arg(widest)));
        const auto raw = QJsonDocument::fromJson(readFile(path)).object();
        for (const auto* key : {"schema", "stem", "stamp", "store", "pid", "started_at", "updated_at", "steps", "progress", "result"})
            QVERIFY2(raw.contains(key), key);
        QCOMPARE(raw.value("steps").toArray().size(), 9);
        QVERIFY(raw.value("steps").toArray().at(4).toObject().contains("log"));

        QVERIFY(stopRun(seen));
        QVERIFY(finishAgent(*agent));
        QCOMPARE(agent->exitCode(), 3);
        QVERIFY2(QFileInfo::exists(QDir(state_).filePath("stopped")), "kyty_precache must receive the SIGTERM and stop by itself");
        RunStatus ended;
        QVERIFY(readStatus(path, &ended));
        QCOMPARE(ended.result, QString("stopped"));
        QCOMPARE(classify(ended), RunKind::Ended);
        QCOMPARE(ended.steps[4].state, QString("pending"));
        QVERIFY(ended.steps[4].detail.contains("resumes"));
        QVERIFY(ended.finishedAt > 0);
        follower.refresh();
        QVERIFY(follower.active() == nullptr);

        QFile::remove(QDir(state_).filePath("slow"));
        QFile::remove(QDir(state_).filePath("stopped"));
        const auto inventories = calls(state_, "precache").size();
        auto again = startAgent(agentCook(s));
        QVERIFY(finishAgent(*again));
        QCOMPARE(again->exitCode(), 0);
        QVERIFY(readStatus(path, &ended));
        QCOMPARE(ended.result, QString("finished"));
        QCOMPARE(ended.steps[4].state, QString("done"));
        QCOMPARE(ended.steps[0].state, QString("skipped"));
        QCOMPARE(calls(state_, "precache").size(), inventories);
        QCOMPARE(calls(state_, "kyty_precache").size(), 2);
    }

    void lockRefusesSecondRun()
    {
        clearState();
        flag("slow");
        const auto s = setup("lock", false);
        Follower follower;
        auto first = startAgent(agentCook(s));
        QVERIFY(waitFor([&] {
            follower.refresh();
            return follower.active() && follower.active()->steps.value(4).state == "running";
        }));
        auto second = startAgent(agentCook(s));
        QVERIFY(finishAgent(*second));
        QCOMPARE(second->exitCode(), 4);
        const auto message = QString::fromUtf8(second->readAllStandardError());
        QVERIFY2(message.contains(QString("already running (pid %1)").arg(first->processId())), qPrintable(message));
        Precook inside(s);
        try {
            inside.start();
            QFAIL("a second run of the same title must be refused");
        } catch (const RunRefused& error) {
            QVERIFY(QString::fromUtf8(error.what()).contains(QString::number(first->processId())));
        }
        QVERIFY(!inside.running());
        QVERIFY(stopRun(*follower.active()));
        QVERIFY(finishAgent(*first));
        QCOMPARE(first->exitCode(), 3);
        RunLock lock;
        QString problem;
        QVERIFY2(lock.acquire(precook::stem(s), &problem), qPrintable(problem));
    }

    void deadAndStalledRuns()
    {
        QProcess gone;
        gone.start("true");
        QVERIFY(gone.waitForFinished());
        const auto dead = sampleRun("DEAD0001_01.000.000", gone.processId(), QDateTime::currentMSecsSinceEpoch());
        QVERIFY(writeStatus(dead));
        QProcess idle;
        idle.start("sleep", {"60"});
        QVERIFY(idle.waitForStarted());
        const auto stalled = sampleRun("SLOW0001_01.000.000", idle.processId(), QDateTime::currentMSecsSinceEpoch() - 60000);
        QVERIFY(writeStatus(stalled));
        Follower follower;
        follower.refresh();
        QVERIFY(follower.active() == nullptr);
        const auto* found = follower.find("DEAD0001_01.000.000");
        QVERIFY(found);
        QCOMPARE(follower.kind(*found), RunKind::Interrupted);
        QCOMPARE(kindText(*found, RunKind::Interrupted), QString("interrupted at step 5"));
        QVERIFY(follower.find("SLOW0001_01.000.000"));
        QCOMPARE(follower.kind(*follower.find("SLOW0001_01.000.000")), RunKind::Stalled);
        QProcess output;
        output.setProcessEnvironment(agentEnvironment());
        output.start(qEnvironmentVariable("PRECOOK_AGENT"), {"status"});
        QVERIFY(output.waitForFinished());
        const auto text = QString::fromUtf8(output.readAllStandardOutput());
        QVERIFY2(text.contains("DEAD0001_01.000.000 · interrupted at step 5"), qPrintable(text));
        QVERIFY(text.contains("SLOW0001_01.000.000 · not responding"));
        QVERIFY(text.contains("[5/9] Precook on the GPU: running"));
        QVERIFY(text.contains("[1/9] Build the precook tool and read the stamp: done"));
        QVERIFY(text.contains(QString("pid %1").arg(gone.processId())));
        idle.kill();
        idle.waitForFinished();
        QFile::remove(statusPath("DEAD0001_01.000.000"));
        QFile::remove(statusPath("SLOW0001_01.000.000"));
    }

    void agentCookFromLibrary()
    {
        clearState();
        const auto s = setup("library", false);
        const auto profile = root_.filePath("profile");
        QDir().mkpath(profile);
        QJsonObject game{{"id", "g1"}, {"name", "A Title"}, {"directory", s.game}, {"executable", s.executable},
                         {"app0", s.assets}, {"title_id", s.title}, {"version", s.version}, {"precook_store", s.store}};
        QJsonObject library{{"games", QJsonArray{game}}, {"runtime", QJsonObject{{"build_dir", s.build}}}, {"selected", "g1"}};
        writeFile(QDir(profile).filePath("library.json"), QJsonDocument(library).toJson());
        auto agent = startAgent({"cook", "g1", "--data-dir", profile, "--cpu-only", "--no-log"});
        QVERIFY(finishAgent(*agent));
        const auto out = QString::fromUtf8(agent->readAllStandardOutput());
        QCOMPARE(agent->exitCode(), 0);
        QVERIFY2(out.contains("[4/9] Fill the store: done"), qPrintable(out));
        QVERIFY(out.contains("Total "));
        RunStatus ended;
        QVERIFY(readStatus(statusPath(precook::stem(s)), &ended));
        QCOMPARE(ended.result, QString("finished"));
        QVERIFY(ended.cpuOnly);
        QCOMPARE(ended.steps[3].state, QString("done"));
        QCOMPARE(ended.steps[4].state, QString("pending"));
        auto unknown = startAgent({"cook", "nobody", "--data-dir", profile});
        QVERIFY(finishAgent(*unknown));
        QCOMPARE(unknown->exitCode(), 2);
        auto missing = startAgent({"cook", "--no-log"});
        QVERIFY(finishAgent(*missing));
        QCOMPARE(missing->exitCode(), 2);
        QVERIFY(QString::fromUtf8(missing->readAllStandardError()).contains("--build"));
    }

    void cleanupTestCase()
    {
        QDir(root_.path()).removeRecursively();
    }
};

QTEST_GUILESS_MAIN(PrecookTest)
#include "precook_test.moc"
