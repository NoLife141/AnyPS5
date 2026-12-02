#include "shader_summary.hpp"

#include <QDateTime>
#include <QTest>

using namespace launcher;

namespace {

const QChar space(0x00A0);

RunStatus sample(const QStringList& states)
{
    static const QStringList ids{"tool", "stem", "collect", "store", "precook", "recover", "keep", "start", "check"};
    RunStatus run;
    run.stem = "ABCD10000_01.000.000";
    run.stamp = "0x00000000000abcde";
    run.store = "/home/player/AnyKyty/precook-store";
    run.game = "/home/player/Games/a-title";
    run.runner = "agent";
    run.pid = 4242;
    for (int i = 0; i < ids.size(); ++i) {
        RunStep step;
        step.id = ids[i];
        step.title = ids[i];
        step.state = i < states.size() ? states[i] : "pending";
        step.logFile = run.store + "/" + ids[i] + ".log";
        run.steps.append(step);
    }
    return run;
}

RunStatus compiling(qint64 done, qint64 total)
{
    auto run = sample({"done", "done", "done", "done", "running", "skipped"});
    run.steps[2].detail = "Compute: 4835 modules · graphics stages prepared";
    run.steps[3].detail = "shared: 16040 shaders, 26003 modules, 3975 pipelines, 0 tessellation layouts, refused 0";
    run.current = 4;
    run.progress = {done, total, "modules and pipelines", 600};
    return run;
}

SummaryInput live(const RunStatus& run, qint64 now)
{
    SummaryInput input;
    input.run = run;
    input.active = true;
    input.now = now;
    return input;
}

} // namespace

class SummaryTest : public QObject
{
    Q_OBJECT

private slots:
    void numbers()
    {
        QCOMPARE(groupedNumber(0), QString("0"));
        QCOMPARE(groupedNumber(999), QString("999"));
        QCOMPARE(groupedNumber(1000), QString("1") + space + "000");
        QCOMPARE(groupedNumber(16040), QString("16") + space + "040");
        QCOMPARE(groupedNumber(1234567), QString("1") + space + "234" + space + "567");
    }

    void times()
    {
        QCOMPARE(durationText(0), QString("0 s"));
        QCOMPARE(durationText(27), QString("27 s"));
        QCOMPARE(durationText(60), QString("1 min"));
        QCOMPARE(durationText(512), QString("8 min 32 s"));
        QCOMPARE(durationText(545), QString("9 min 5 s"));
        QCOMPARE(durationText(3600), QString("1 h"));
        QCOMPARE(durationText(3900), QString("1 h 5 min"));
        QCOMPARE(roughDuration(20), QString("less than a minute"));
        QCOMPARE(roughDuration(33 * 60 + 8), QString("33 min"));
        QCOMPARE(etaText(-1), QString());
        QCOMPARE(etaText(40), QString("Less than a minute left"));
        QCOMPARE(etaText(600), QString("About 10 min left"));
        QCOMPARE(etaText(940), QString("About 16 min left"));
        QCOMPARE(etaText(4800), QString("About 1 h 20 min left"));
    }

    void ninePhasesToFour()
    {
        const auto phases = phasesOf(sample({}), ShaderMode::Fresh);
        QCOMPARE(phases.size(), 4);
        QCOMPARE(phases[0].title, QString("Getting ready"));
        QCOMPARE(phases[1].title, QString("Finding the game's shaders"));
        QCOMPARE(phases[2].title, QString("Compiling them for your graphics card"));
        QCOMPARE(phases[3].title, QString("Checking in game"));
        const QList<QPair<int, int>> spans{{0, 1}, {2, 3}, {4, 6}, {7, 8}};
        for (int i = 0; i < 4; ++i) {
            QCOMPARE(phases[i].first, spans[i].first);
            QCOMPARE(phases[i].last, spans[i].second);
            QCOMPARE(phases[i].state, PhaseState::Waiting);
        }
    }

    void phaseStates()
    {
        auto run = compiling(26339, 29964);
        const auto phases = phasesOf(run, ShaderMode::Running);
        QCOMPARE(phases[0].state, PhaseState::Done);
        QCOMPARE(phases[1].state, PhaseState::Done);
        QCOMPARE(phases[1].detail, QString("16") + space + "040 shaders found");
        QCOMPARE(phases[2].state, PhaseState::Working);
        QCOMPARE(phases[2].detail, QString("26") + space + "339 of 29" + space + "964");
        QVERIFY(phases[2].note.isEmpty());
        QCOMPARE(phases[3].state, PhaseState::Waiting);
        QVERIFY(phases[3].detail.isEmpty());

        run = sample({"done", "running"});
        QCOMPARE(phasesOf(run, ShaderMode::Running)[0].state, PhaseState::Working);
        run = sample({"done", "done", "running"});
        QCOMPARE(phasesOf(run, ShaderMode::Running)[1].detail, QString("Reading the game's files"));
        run = sample({"done", "done", "done", "done", "done", "running"});
        QCOMPARE(phasesOf(run, ShaderMode::Running)[2].detail, QString("Recovering after a driver crash"));
        run = sample({"done", "done", "failed"});
        QCOMPARE(phasesOf(run, ShaderMode::Failed)[1].state, PhaseState::Failed);
        QCOMPARE(phasesOf(run, ShaderMode::Failed)[2].state, PhaseState::Waiting);
    }

    void crashRecoveryIsANote()
    {
        auto run = compiling(100, 200);
        run.steps[5].state = "done";
        run.steps[5].detail = "Refused 1 shader(s) that crashed the driver, last 00000000000000ab; they build in game";
        auto phases = phasesOf(run, ShaderMode::Running);
        QCOMPARE(phases.size(), 4);
        QCOMPARE(phases[2].state, PhaseState::Working);
        QCOMPARE(phases[2].note, QString("1 shader skipped after a driver crash: it compiles in game instead"));
        run.steps[5].detail = "Refused 3 shader(s) that crashed the driver, last 00000000000000ab; they build in game";
        for (int i = 4; i < 7; ++i)
            run.steps[i].state = "done";
        run.progress = {};
        phases = phasesOf(run, ShaderMode::Paused);
        QCOMPARE(phases[2].state, PhaseState::Done);
        QCOMPARE(phases[2].detail, QString("All compiled"));
        QCOMPARE(phases[2].note, QString("3 shaders skipped after a driver crash: they compile in game instead"));
        for (const auto& phase : phases)
            QVERIFY(!phase.note.contains("00000000000000ab"));
    }

    void overallIsWeighted()
    {
        QCOMPARE(overallFraction(sample({})), 0.0);
        auto run = compiling(50, 100);
        QVERIFY(qAbs(overallFraction(run) - 0.58) < 1e-9);
        const auto now = QDateTime::currentMSecsSinceEpoch();
        run.startedAt = now - (33 * 60 + 8) * 1000;
        auto summary = summarize(live(run, now));
        QCOMPARE(summary.mode, ShaderMode::Running);
        QCOMPARE(summary.percent, 58);
        QCOMPARE(summary.headline, QString("Preparing shaders · 58 %"));
        QCOMPARE(summary.sub, QString("About 10 min left"));
        QCOMPARE(summary.since, QString("Started at %1 · 33 min so far").arg(QDateTime::fromMSecsSinceEpoch(run.startedAt).toString("HH:mm")));
        QCOMPARE(summary.action, ShaderAction::Pause);

        run = sample({"done", "done", "running"});
        run.steps[2].elapsedMs = 60000;
        const auto early = overallFraction(run);
        run.steps[2].elapsedMs = 600000;
        const auto later = overallFraction(run);
        QVERIFY(early > 0.025 && early < later);
        QVERIFY(later < 0.205);
        run.steps[2].state = "done";
        QVERIFY(overallFraction(run) >= later);

        run = compiling(10, 100);
        auto input = live(run, now);
        input.floor = 0.5;
        QCOMPARE(summarize(input).percent, 50);
        input.active = false;
        QVERIFY(summarize(input).percent < 50);
    }

    void modesAndActions()
    {
        SummaryInput input;
        input.run = sample({});
        auto summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Fresh);
        QCOMPARE(summary.action, ShaderAction::Prepare);
        QCOMPARE(actionText(summary.action), QString("Prepare shaders"));

        input.run = compiling(50, 100);
        input.run.current = -1;
        input.run.steps[4].state = "pending";
        input.run.steps[4].detail = "Stopped and saved (exit 143): Prepare shaders resumes here.";
        input.run.resume = input.run.progress;
        input.run.progress = {};
        summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Paused);
        QCOMPARE(summary.headline, QString("Paused at 58 %. Resume continues where it stopped."));
        QCOMPARE(summary.phases[2].state, PhaseState::Paused);
        QCOMPARE(summary.phases[2].detail, QString("Paused at 50 of 100"));
        QCOMPARE(actionText(summary.action), QString("Resume"));

        input.active = true;
        input.stopping = true;
        summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Stopping);
        QCOMPARE(summary.headline, QString("Pausing at 58 %…"));
        QCOMPARE(actionText(summary.action), QString("Pause"));
        input.stopping = false;
        input.stalled = true;
        QCOMPARE(summarize(input).mode, ShaderMode::Stalled);
        input.active = false;
        input.stalled = false;

        input.run = sample({"done", "done", "failed"});
        input.run.steps[2].detail = "The scan of the title failed (exit 3). Read the log of this step.";
        summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Failed);
        QCOMPARE(summary.headline, QString("Something went wrong while finding the game's shaders. Try again; if it happens again, show details to read the log."));
        QCOMPARE(actionText(summary.action), QString("Try again"));
        input.run = sample({"done", "done", "done", "done", "failed"});
        input.run.steps[4].detail = "This GPU or driver is not the one the title last ran on (exit 12). Precook on the PC that plays the title.";
        QCOMPARE(summarize(input).headline, QString("This graphics card or driver is not the one the game last ran on. Prepare shaders on the PC you play on."));

        input.run = sample({"done", "skipped", "skipped", "skipped", "skipped", "skipped", "skipped", "done"});
        input.run.steps[8].detail = "Waiting for a session: press Play, play the first scenes, then quit.";
        summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Ready);
        QCOMPARE(summary.percent, 100);
        QCOMPARE(summary.headline, QString("Ready. The game will start with no shader compilation."));
        QCOMPARE(summary.sub, QString("Play once: the launcher checks that nothing compiles."));
        QCOMPARE(summary.phases[3].state, PhaseState::Waiting);
        QCOMPARE(summary.phases[3].detail, QString("Play once: the launcher checks that nothing compiles"));
        QCOMPARE(actionText(summary.action), QString("Play"));

        input.run.steps[8].state = "done";
        input.run.steps[8].detail = "Nothing compiled in game: 0 pipeline compilation(s), 0 shader translation(s) in game";
        summary = summarize(input);
        QCOMPARE(summary.phases[3].state, PhaseState::Done);
        QCOMPARE(summary.phases[3].detail, QString("No compilation in game"));
        QCOMPARE(summary.sub, QString("Checked in game: nothing compiled."));

        input.run.steps[8].state = "failed";
        input.run.steps[8].detail = "3 pipeline compilation(s), 2 shader translation(s) in game. Report them with the audit output (docs/user/PRECOOK.md).";
        summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::CheckFailed);
        QCOMPARE(summary.phases[3].state, PhaseState::Failed);
        QCOMPARE(summary.phases[3].detail, QString("5 shaders still compiled in game"));
        QCOMPARE(actionText(summary.action), QString("Play"));

        input.run.steps[8].state = "skipped";
        input.run.steps[8].detail = "Last check: 1 pipeline compilation(s), 0 shader translation(s) in game";
        QCOMPARE(summarize(input).phases[3].detail, QString("1 shader still compiled in game"));
    }

    void cpuOnlyIsPausedWithANote()
    {
        SummaryInput input;
        input.run = sample({"done", "done", "done", "done"});
        for (int i = 4; i < 9; ++i)
            input.run.steps[i].detail = "Not run: CPU steps only.";
        const auto summary = summarize(input);
        QCOMPARE(summary.mode, ShaderMode::Paused);
        QCOMPARE(summary.percent, 21);
        QVERIFY(summary.phases[2].note.contains("CPU steps only"));
    }

    void nothingTechnical()
    {
        auto run = compiling(26339, 29964);
        run.steps[4].detail = "compute 3934/4835 · graphics 18444/21168 · pipelines 3961 · failures 0";
        const auto now = QDateTime::currentMSecsSinceEpoch();
        run.startedAt = now - 600000;
        QList<ShaderSummary> all{summarize(live(run, now))};
        SummaryInput idle;
        idle.run = run;
        idle.run.steps[4].state = "failed";
        idle.run.steps[4].detail = "cache_store.py driver-cache-env failed (exit 2).";
        all.append(summarize(idle));
        idle.run.steps[4].state = "pending";
        idle.run.steps[4].detail = "Stopped and saved (exit 143): Prepare shaders resumes here.";
        all.append(summarize(idle));
        for (const auto& summary : all) {
            QStringList texts{summary.headline, summary.sub, summary.since};
            for (const auto& phase : summary.phases)
                texts << phase.title << phase.detail << phase.note;
            for (const auto& text : texts) {
                for (const auto* word : {"ABCD10000", "0x", "/home", "4242", "step", "Step", "compute", "pipelines", ".py", "exit", "pid", "stamp", "store"})
                    QVERIFY2(!text.contains(QLatin1String(word)), qPrintable(text));
            }
        }
    }

    void progressLinesLeaveTheLog()
    {
        const QByteArray log = "[kyty] start\nprecook-progress {\"seconds\":1}\nkyty_precache: 1 s\nprecook-progress {\"seconds\":2}\n[kyty] end";
        QCOMPARE(withoutProgress(log), QString("[kyty] start\nkyty_precache: 1 s\n[kyty] end"));
    }

    void resumeSurvivesTheStatusFile()
    {
        auto run = compiling(50, 100);
        run.resume = {40, 90, {}, -1};
        auto back = RunStatus::fromJson(run.toJson());
        QCOMPARE(back.resume.done, qint64(40));
        QCOMPARE(back.resume.total, qint64(90));
        run.resume = {};
        back = RunStatus::fromJson(run.toJson());
        QVERIFY(!back.resume.valid());
        QVERIFY(run.toJson().value("resume_progress").isNull());
    }
};

QTEST_GUILESS_MAIN(SummaryTest)
#include "summary_test.moc"
