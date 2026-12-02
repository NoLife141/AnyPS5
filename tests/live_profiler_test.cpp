#include "core.hpp"
#include "precook.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>

using namespace launcher;

class LiveProfilerTest : public QObject
{
    Q_OBJECT

private slots:
    void buildsGameAndProfilerCommandsAndEnvironments()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path());
        const QString gameDir = root.filePath("game");
        const QString checkoutDir = root.filePath("checkout");
        const QString binDir = root.filePath("bin");
        QVERIFY(root.mkpath("game/app0"));
        QVERIFY(root.mkpath("checkout/tools"));
        QVERIFY(root.mkpath("bin"));

#ifdef Q_OS_WIN
        const QString gameBin = QDir(gameDir).filePath("eboot.exe");
        const QString pythonName = QStringLiteral("python.exe");
#else
        const QString gameBin = QDir(gameDir).filePath("eboot.elf");
        const QString pythonName = QStringLiteral("python3");
#endif
        {
            QFile f(gameBin);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("stub");
        }
        const QString scriptPath = QDir(checkoutDir).filePath("tools/frame-live.py");
        {
            QFile f(scriptPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("print('ok')\n");
        }
        const QString fakePython = QDir(binDir).filePath(pythonName);
        {
            QFile f(fakePython);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("#!/bin/sh\nexit 0\n");
            QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        }

        Game game;
        game.name = QStringLiteral("A Title");
        game.directory = gameDir;
        game.app0 = QDir(gameDir).filePath("app0");

        Runtime runtime;
        runtime.checkout = checkoutDir;

        const QDateTime stamp(QDate(2026, 12, 2), QTime(21, 30, 45));
        const QString profileDir = frameProfileDirectory(game, stamp);
        QCOMPARE(profileDir, QDir(gameDir).filePath("_FrameProfile/2026-12-02_21-30-45"));

        const auto plainCmd = launchCommand(game, runtime);
        QVERIFY(!plainCmd.environment.contains("KYTY_FRAME_PROFILE"));

        auto gameCmd = launchCommand(game, runtime, {}, profileDir);
        QCOMPARE(gameCmd.program, gameBin);
        QCOMPARE(gameCmd.directory, gameDir);
        QCOMPARE(gameCmd.environment.value("KYTY_FRAME_PROFILE"), profileDir);

        QProcessEnvironment sessionEnv;
        sessionEnv.insert("PATH", binDir);
        sessionEnv.insert("WAYLAND_DISPLAY", "wayland-0");
        sessionEnv.insert("DISPLAY", ":0");
        sessionEnv.insert("XAUTHORITY", "/tmp/test-xauth");
        sessionEnv.insert("KYTY_FRAME_PROFILE", profileDir);

        const auto waylandGameEnv = precook::driverEnvironment(
            sessionEnv, QStringLiteral("unset DISPLAY XAUTHORITY\nexport __GL_SHADER_DISK_CACHE=1\n"), false);
        QVERIFY(!waylandGameEnv.contains("DISPLAY"));
        QVERIFY(!waylandGameEnv.contains("XAUTHORITY"));
        QCOMPARE(waylandGameEnv.value("KYTY_FRAME_PROFILE"), profileDir);

        const auto plan = liveProfilerCommand(runtime, profileDir, sessionEnv);
        QVERIFY2(plan.error.isEmpty(), qPrintable(plan.error));
        QCOMPARE(QFileInfo(plan.command.program).canonicalFilePath(), QFileInfo(fakePython).canonicalFilePath());
        QCOMPARE(plan.command.arguments, (QStringList{scriptPath, profileDir}));
        QVERIFY(!plan.command.arguments.contains("--pid"));
        QCOMPARE(plan.command.directory, checkoutDir);
        QCOMPARE(plan.command.environment.value("DISPLAY"), QString(":0"));
        QCOMPARE(plan.command.environment.value("XAUTHORITY"), QString("/tmp/test-xauth"));
    }

    void reportsClearErrorsWhenUnavailable()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString profileDir = QDir(temp.path()).filePath("_FrameProfile/2026-12-02_21-30-45");

        QProcessEnvironment emptyPath;
        emptyPath.insert("PATH", temp.path());

        Runtime noCheckout;
        const auto missingCheckout = liveProfilerCommand(noCheckout, profileDir, emptyPath);
        QVERIFY(!missingCheckout.error.isEmpty());

        Runtime missingScript;
        missingScript.checkout = temp.path();
        const auto noScript = liveProfilerCommand(missingScript, profileDir, emptyPath);
        QVERIFY(!noScript.error.isEmpty());
        QVERIFY(noScript.error.contains("frame-live.py"));

        QVERIFY(QDir(temp.path()).mkpath("tools"));
        {
            QFile f(QDir(temp.path()).filePath("tools/frame-live.py"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("pass\n");
        }
        const auto noPython = liveProfilerCommand(missingScript, profileDir, emptyPath);
        QVERIFY(!noPython.error.isEmpty());
        QVERIFY(noPython.error.contains("Python", Qt::CaseInsensitive));
    }
};

QTEST_MAIN(LiveProfilerTest)
#include "live_profiler_test.moc"
