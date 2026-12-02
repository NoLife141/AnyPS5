#pragma once

#include "runstate.hpp"

#include <QList>
#include <QString>

namespace launcher {

enum class PhaseState { Waiting, Working, Done, Paused, Failed };

struct Phase
{
    QString title;
    PhaseState state = PhaseState::Waiting;
    QString detail;
    QString note;
    int first = 0;
    int last = 0;
};

enum class ShaderMode { Fresh, Running, Stopping, Stalled, Paused, Failed, Ready, CheckFailed };

enum class ShaderAction { Prepare, Pause, Resume, Retry, Play };

struct SummaryInput
{
    RunStatus run;
    bool active = false;
    bool stopping = false;
    bool stalled = false;
    double floor = 0;
    qint64 now = 0;
};

struct ShaderSummary
{
    ShaderMode mode = ShaderMode::Fresh;
    double fraction = 0;
    int percent = 0;
    QString headline;
    QString sub;
    QString since;
    QList<Phase> phases;
    ShaderAction action = ShaderAction::Prepare;
};

QString groupedNumber(qint64 value);
QString durationText(qint64 seconds);
QString roughDuration(qint64 seconds);
QString etaText(qint64 seconds);
QString actionText(ShaderAction action);
QString withoutProgress(const QByteArray& data);
double overallFraction(const RunStatus& run);
ShaderMode modeOf(const SummaryInput& input);
QList<Phase> phasesOf(const RunStatus& run, ShaderMode mode);
QString failureText(const RunStatus& run);
ShaderSummary summarize(const SummaryInput& input);

} // namespace launcher
