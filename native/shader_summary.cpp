#include "shader_summary.hpp"

#include <QDateTime>
#include <QRegularExpression>

#include <array>
#include <cmath>

namespace launcher {
namespace {

using namespace Qt::StringLiterals;

constexpr int prepSteps = 8;
constexpr std::array<double, prepSteps> weights{2, 0.5, 18, 0.5, 74, 0, 4, 1};
constexpr std::array<double, prepSteps> typicalSeconds{30, 1, 480, 10, 1800, 30, 60, 20};

struct Range
{
    const char16_t* title;
    int first;
    int last;
};

constexpr std::array<Range, 4> ranges{{
    {u"Getting ready", 0, 1},
    {u"Finding the game's shaders", 2, 3},
    {u"Compiling them for your graphics card", 4, 6},
    {u"Checking in game", 7, 8},
}};

constexpr std::array<const char16_t*, 4> doing{
    u"getting ready",
    u"finding the game's shaders",
    u"compiling them for your graphics card",
    u"checking in game",
};

bool complete(const RunStep& step)
{
    return step.state == u"done"_s || step.state == u"skipped"_s;
}

bool complete(const RunStatus& run, int index)
{
    return index < run.steps.size() && complete(run.steps[index]);
}

QString state(const RunStatus& run, int index)
{
    return index < run.steps.size() ? run.steps[index].state : u"pending"_s;
}

QString detail(const RunStatus& run, int index)
{
    return index < run.steps.size() ? run.steps[index].detail : QString();
}

qint64 captured(const QString& text, const QString& pattern, int group = 1)
{
    const auto match = QRegularExpression(pattern).match(text);
    return match.hasMatch() ? match.captured(group).toLongLong() : -1;
}

QString plural(qint64 count, const QString& one, const QString& many)
{
    return count == 1 ? one : many.arg(groupedNumber(count));
}

int phaseOf(int step)
{
    for (int i = 0; i < int(ranges.size()); ++i)
        if (step >= ranges[i].first && step <= ranges[i].last)
            return i;
    return int(ranges.size()) - 1;
}

int failedStep(const RunStatus& run)
{
    for (int i = 0; i < run.steps.size(); ++i)
        if (run.steps[i].state == u"failed"_s)
            return i;
    return -1;
}

int firstOpen(const RunStatus& run)
{
    for (int i = 0; i < run.steps.size() && i < prepSteps; ++i)
        if (!complete(run.steps[i]))
            return i;
    return -1;
}

QString inGameText(const QString& text)
{
    const auto compiles = captured(text, uR"((\d+) pipeline compilation)"_s);
    const auto translations = captured(text, uR"((\d+) shader translation)"_s);
    if (compiles < 0 || translations < 0)
        return {};
    const auto total = compiles + translations;
    if (total == 0)
        return u"No compilation in game"_s;
    return plural(total, u"1 shader still compiled in game"_s, u"%1 shaders still compiled in game"_s);
}

RunProgress known(const RunStatus& run)
{
    return run.progress.valid() ? run.progress : run.resume;
}

QString compiledOf(const RunProgress& progress)
{
    return u"%1 of %2"_s.arg(groupedNumber(progress.done), groupedNumber(progress.total));
}

void describe(Phase& phase, int index, const RunStatus& run)
{
    const auto current = [&] {
        for (int i = phase.first; i <= phase.last; ++i)
            if (state(run, i) == u"running"_s)
                return i;
        return -1;
    }();
    switch (phase.state) {
    case PhaseState::Waiting:
        break;
    case PhaseState::Failed:
        phase.detail = u"Stopped on an error"_s;
        break;
    case PhaseState::Paused:
        phase.detail = index == 2 && known(run).valid() ? u"Paused at "_s + compiledOf(known(run)) : u"Paused"_s;
        break;
    case PhaseState::Done:
        phase.detail = u"Done"_s;
        break;
    case PhaseState::Working:
        switch (current) {
        case 0: phase.detail = u"Building the preparation tool"_s; break;
        case 1: phase.detail = u"Naming the game"_s; break;
        case 2: phase.detail = u"Reading the game's files"_s; break;
        case 3: phase.detail = u"Saving the list of shaders"_s; break;
        case 4:
            phase.detail = run.progress.valid() ? compiledOf(run.progress)
                         : run.resume.valid()   ? u"Resuming at "_s + compiledOf(run.resume)
                                                : u"Starting"_s;
            break;
        case 5: phase.detail = u"Recovering after a driver crash"_s; break;
        case 6: phase.detail = u"Saving the result"_s; break;
        case 7: phase.detail = u"Getting the game ready"_s; break;
        default: phase.detail = u"Checking the last session"_s; break;
        }
        break;
    }
    if (index == 1 && phase.state == PhaseState::Done) {
        const auto found = captured(detail(run, 3), uR"((\d+) shaders)"_s);
        if (found >= 0)
            phase.detail = plural(found, u"1 shader found"_s, u"%1 shaders found"_s);
    }
    if (index == 2) {
        if (phase.state == PhaseState::Done)
            phase.detail = u"All compiled"_s;
        const auto skipped = captured(detail(run, 5), uR"(Refused (\d+) shader)"_s);
        if (skipped > 0)
            phase.note = plural(skipped, u"1 shader skipped after a driver crash: it compiles in game instead"_s,
                                u"%1 shaders skipped after a driver crash: they compile in game instead"_s);
        else if (state(run, 4) == u"running"_s && detail(run, 4).startsWith(u"Driver crash"_s))
            phase.note = u"The graphics driver crashed: that shader is skipped and compiling goes on"_s;
        else if (detail(run, 4).startsWith(u"Not run: CPU"_s))
            phase.note = u"Not run this time: “CPU steps only” is on in Options"_s;
    }
    if (index == 3) {
        const auto check = detail(run, 8);
        const auto checkState = state(run, 8);
        if (complete(run, 7) && checkState == u"pending"_s) {
            phase.state = PhaseState::Waiting;
            phase.detail = u"Play once: the launcher checks that nothing compiles"_s;
        } else if (checkState == u"done"_s) {
            phase.detail = u"No compilation in game"_s;
        } else if (checkState == u"skipped"_s) {
            const auto text = inGameText(check);
            phase.detail = text.isEmpty() ? u"Not checked in game yet"_s : text;
        } else if (checkState == u"failed"_s) {
            if (const auto text = inGameText(check); !text.isEmpty()) {
                phase.detail = text;
                phase.note = u"Show details to see which ones, and report them"_s;
            } else if (check.contains(u"never reached a draw"_s)) {
                phase.detail = u"The session ended too early to check. Play a little longer next time"_s;
            } else {
                phase.detail = u"The last session could not be checked. Play once more"_s;
            }
        }
    }
}

} // namespace

QString groupedNumber(qint64 value)
{
    auto digits = QString::number(value < 0 ? -value : value);
    for (auto at = digits.size() - 3; at > 0; at -= 3)
        digits.insert(at, QChar(0x00A0));
    return value < 0 ? u'-' + digits : digits;
}

QString durationText(qint64 seconds)
{
    seconds = std::max<qint64>(0, seconds);
    if (seconds < 60)
        return u"%1 s"_s.arg(seconds);
    if (seconds < 3600)
        return seconds % 60 ? u"%1 min %2 s"_s.arg(seconds / 60).arg(seconds % 60) : u"%1 min"_s.arg(seconds / 60);
    const auto minutes = seconds % 3600 / 60;
    return minutes ? u"%1 h %2 min"_s.arg(seconds / 3600).arg(minutes) : u"%1 h"_s.arg(seconds / 3600);
}

QString roughDuration(qint64 seconds)
{
    if (seconds < 60)
        return u"less than a minute"_s;
    return durationText(seconds - seconds % 60);
}

QString etaText(qint64 seconds)
{
    if (seconds < 0)
        return {};
    if (seconds < 60)
        return u"Less than a minute left"_s;
    const auto minutes = (seconds + 30) / 60;
    return u"About %1 left"_s.arg(durationText(minutes * 60));
}

QString actionText(ShaderAction action)
{
    switch (action) {
    case ShaderAction::Prepare: return u"Prepare shaders"_s;
    case ShaderAction::Pause: return u"Pause"_s;
    case ShaderAction::Resume: return u"Resume"_s;
    case ShaderAction::Retry: return u"Try again"_s;
    case ShaderAction::Play: return u"Play"_s;
    }
    return {};
}

QString withoutProgress(const QByteArray& data)
{
    QStringList kept;
    for (const auto& row : data.split('\n'))
        if (!row.startsWith("precook-progress "))
            kept.append(QString::fromUtf8(row));
    return kept.join(u'\n');
}

double overallFraction(const RunStatus& run)
{
    if (run.steps.size() < prepSteps)
        return 0;
    double total = 0;
    double reached = 0;
    for (int i = 0; i < prepSteps; ++i) {
        const auto& step = run.steps[i];
        total += weights[i];
        if (complete(step)) {
            reached += weights[i];
            continue;
        }
        double inner = 0;
        if (const auto progress = known(run); i == 4 && progress.valid())
            inner = std::min(0.999, double(progress.done) / double(progress.total));
        else if (step.state == u"running"_s)
            inner = 0.9 * (1 - std::exp(-double(step.elapsedMs) / 1000.0 / typicalSeconds[i]));
        reached += weights[i] * inner;
    }
    return total > 0 ? std::clamp(reached / total, 0.0, 1.0) : 0;
}

ShaderMode modeOf(const SummaryInput& input)
{
    const auto& run = input.run;
    if (input.active)
        return input.stopping ? ShaderMode::Stopping : input.stalled ? ShaderMode::Stalled : ShaderMode::Running;
    if (const auto failed = failedStep(run); failed >= 0)
        return failed == 8 ? ShaderMode::CheckFailed : ShaderMode::Failed;
    if (run.steps.size() >= prepSteps && firstOpen(run) < 0)
        return ShaderMode::Ready;
    for (int i = 0; i < run.steps.size() && i < prepSteps; ++i)
        if (complete(run.steps[i]) || run.steps[i].elapsedMs > 0)
            return ShaderMode::Paused;
    return known(run).valid() ? ShaderMode::Paused : ShaderMode::Fresh;
}

QList<Phase> phasesOf(const RunStatus& run, ShaderMode mode)
{
    QList<Phase> phases;
    const auto open = firstOpen(run);
    for (int index = 0; index < int(ranges.size()); ++index) {
        Phase phase;
        phase.title = QString::fromUtf16(ranges[index].title);
        phase.first = ranges[index].first;
        phase.last = ranges[index].last;
        bool failed = false;
        bool running = false;
        bool all = true;
        for (int i = phase.first; i <= phase.last; ++i) {
            const auto now = state(run, i);
            failed |= now == u"failed"_s;
            running |= now == u"running"_s;
            all &= complete(run, i);
        }
        if (failed)
            phase.state = PhaseState::Failed;
        else if (running)
            phase.state = PhaseState::Working;
        else if (all)
            phase.state = PhaseState::Done;
        else if (mode == ShaderMode::Paused && open >= 0 && phaseOf(open) == index)
            phase.state = PhaseState::Paused;
        describe(phase, index, run);
        phases.append(phase);
    }
    return phases;
}

QString failureText(const RunStatus& run)
{
    const auto failed = failedStep(run);
    const auto message = failed >= 0 && !run.steps[failed].detail.isEmpty() ? run.steps[failed].detail : run.message;
    if (message.contains(u"not the one the title last ran on"_s))
        return u"This graphics card or driver is not the one the game last ran on. Prepare shaders on the PC you play on."_s;
    if (message.contains(u"Vulkan device could not be created"_s))
        return u"The graphics card could not be used. Check its driver, then try again."_s;
    if (message.contains(u"times in a row"_s))
        return u"The graphics driver crashed again and again. Update the driver, then try again."_s;
    if (message.contains(u"did not build"_s))
        return u"The preparation tool could not be built. Build AnyKyty again, then try again."_s;
    if (message.contains(u"was not found. Install it"_s))
        return u"A program the preparation needs is missing. Show details to see which one."_s;
    if (message.contains(u"Cannot create the precook store"_s))
        return u"The shader folder cannot be created. Choose another folder in Edit game, then try again."_s;
    const auto phase = failed >= 0 ? phaseOf(failed) : 0;
    return u"Something went wrong while %1. Try again; if it happens again, show details to read the log."_s
        .arg(QString::fromUtf16(doing[phase]));
}

ShaderSummary summarize(const SummaryInput& input)
{
    ShaderSummary summary;
    const auto& run = input.run;
    summary.mode = modeOf(input);
    summary.phases = phasesOf(run, summary.mode);
    const bool ready = summary.mode == ShaderMode::Ready || summary.mode == ShaderMode::CheckFailed;
    summary.fraction = ready ? 1.0 : overallFraction(run);
    if (input.active)
        summary.fraction = std::max(summary.fraction, std::min(input.floor, 0.999));
    summary.percent = ready ? 100 : std::min(99, int(std::floor(summary.fraction * 100 + 1e-6)));
    const auto percent = u"%1 %"_s.arg(summary.percent);
    if (input.active && run.startedAt > 0) {
        const auto start = QDateTime::fromMSecsSinceEpoch(run.startedAt).toString(u"HH:mm"_s);
        summary.since = u"Started at %1 · %2 so far"_s.arg(start, roughDuration((input.now - run.startedAt) / 1000));
    }
    switch (summary.mode) {
    case ShaderMode::Fresh:
        summary.headline = u"Shaders are not prepared yet."_s;
        summary.sub = u"Prepare them once, so the game does not stop to compile shaders while you play. It takes a while, and you can pause at any time."_s;
        summary.action = ShaderAction::Prepare;
        break;
    case ShaderMode::Running:
        summary.headline = u"Preparing shaders · "_s + percent;
        summary.sub = state(run, 4) == u"running"_s ? etaText(run.progress.etaSeconds) : QString();
        summary.action = ShaderAction::Pause;
        break;
    case ShaderMode::Stopping:
        summary.headline = u"Pausing at %1…"_s.arg(percent);
        summary.sub = u"The shaders being compiled finish first, then everything is saved."_s;
        summary.action = ShaderAction::Pause;
        break;
    case ShaderMode::Stalled:
        summary.headline = u"Preparing shaders · "_s + percent;
        summary.sub = u"No news from it for a while. If this lasts, pause it, then resume."_s;
        summary.action = ShaderAction::Pause;
        break;
    case ShaderMode::Paused:
        summary.headline = u"Paused at %1. Resume continues where it stopped."_s.arg(percent);
        summary.action = ShaderAction::Resume;
        break;
    case ShaderMode::Failed:
        summary.headline = failureText(run);
        summary.action = ShaderAction::Retry;
        break;
    case ShaderMode::Ready:
        summary.headline = u"Ready. The game will start with no shader compilation."_s;
        summary.sub = state(run, 8) == u"pending"_s ? u"Play once: the launcher checks that nothing compiles."_s
                    : state(run, 8) == u"done"_s   ? u"Checked in game: nothing compiled."_s
                                                   : summary.phases.last().detail + u'.';
        summary.action = ShaderAction::Play;
        break;
    case ShaderMode::CheckFailed:
        summary.headline = u"Ready, but some shaders still compiled in game."_s;
        summary.sub = summary.phases.last().detail + u'.';
        summary.action = ShaderAction::Play;
        break;
    }
    return summary;
}

} // namespace launcher
