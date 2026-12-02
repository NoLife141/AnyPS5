#include "telemetry.hpp"

#include "components.hpp"

#include <QDateTime>
#include <QFile>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPainter>
#include <QRegularExpression>
#include <QStyle>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace launcher {
namespace {

const QColor moduleInk("#818CF8");
const QColor pipelineInk("#FBBF24");

QString number(qint64 value)
{
    return QLocale(QLocale::English).toString(value);
}

QString duration(double raw)
{
    const auto seconds = std::max(0, qRound(raw));
    if (seconds >= 3600)
        return QString("%1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60, 2, 10, QChar('0'));
    if (seconds >= 60)
        return QString("%1 min %2 s").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
    return QString("%1 s").arg(seconds);
}

QProgressBar* progressBar(const QString& role = {})
{
    auto* bar = new QProgressBar;
    bar->setObjectName(role);
    bar->setTextVisible(false);
    bar->setRange(0, 1000);
    bar->setFixedHeight(8);
    bar->setValue(0);
    return bar;
}

double fraction(qint64 done, qint64 count)
{
    return count > 0 ? std::clamp(static_cast<double>(done) / count, 0.0, 1.0) : 0;
}

std::pair<quint64, quint64> memoryUsage()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX stats{};
    stats.dwLength = sizeof(stats);
    if (GlobalMemoryStatusEx(&stats))
        return {stats.ullAvailPhys, stats.ullTotalPhys};
#elif defined(Q_OS_LINUX)
    QFile file("/proc/meminfo");
    quint64 available = 0;
    quint64 total = 0;
    if (file.open(QIODevice::ReadOnly)) {
        while (!file.atEnd() && (!available || !total)) {
            const auto header = file.readLine().simplified().split(' ');
            if (header.size() < 2)
                continue;
            if (header.front() == "MemAvailable:")
                available = header[1].toULongLong() * 1024;
            if (header.front() == "MemTotal:")
                total = header[1].toULongLong() * 1024;
        }
    }
    return {available, total};
#endif
    return {};
}

} // namespace

void CookState::start(const QString& id, int seconds)
{
    *this = CookState{};
    gameId = id;
    timeLimit = seconds;
    status = "Starting";
    clock.start();
}

double CookState::elapsed() const
{
    return terminalTime >= 0 ? terminalTime : (clock.isValid() ? clock.elapsed() / 1000.0 : 0);
}

qint64 CookState::done() const { return modules.done + pipelines.done; }

qint64 CookState::total() const
{
    return modules.total >= 0 && pipelines.total >= 0 ? modules.total + pipelines.total : 0;
}

void CookState::addEvent(const QString& message)
{
    events.prepend(duration(elapsed()) + "  " + message);
    if (events.size() > 5)
        events.removeLast();
}

void CookState::update(qint64 moduleDone, qint64 pipelineDone)
{
    if (moduleDone < modules.done || pipelineDone < pipelines.done)
        return;
    const auto at = elapsed();
    if (!history.isEmpty() && (moduleDone > modules.done || pipelineDone > pipelines.done))
        addEvent(QString("+%1 modules  ·  +%2 pipelines").arg(number(moduleDone - modules.done),
                                                               number(pipelineDone - pipelines.done)));
    modules.done = moduleDone;
    pipelines.done = pipelineDone;
    if (history.isEmpty() || at - history.back().at >= .8) {
        auto expired = std::lower_bound(history.begin(), history.end(), at - 1802,
                                        [](const RateSample& sample, double limit) { return sample.at < limit; });
        history.erase(history.begin(), expired);
        history.append({at, moduleDone, pipelineDone});
    }
}

std::array<double, 2> CookState::rate() const
{
    if (history.size() < 2 || elapsed() - history.back().at > 60)
        return {0, 0};
    const auto& last = history.back();
    const auto first = std::lower_bound(history.begin(), history.end(), last.at - 60,
                                        [](const RateSample& sample, double limit) { return sample.at < limit; });
    const auto seconds = std::max(1.0, last.at - first->at);
    return {(last.modules - first->modules) * 60 / seconds,
            (last.pipelines - first->pipelines) * 60 / seconds};
}

void CookState::feed(const QString& line)
{
    if (!clock.isValid() || terminalTime >= 0)
        return;
    static const QString prefix = "precook-progress ";
    static const QRegularExpression tick(
        R"(kyty_precache: (\d+) s, modules en file (\d+) \(dont calculs (\d+)\), pipelines en file (\d+), en cours (\d+), scan (\d+), modules faits (\d+), pipelines faits (\d+))");
    static const QRegularExpression manifest(R"(Pipeline manifest: (\d+)/(\d+) modules, (\d+)/(\d+) pipelines)");
    static const QRegularExpression summary(
        R"(Pipeline manifest: (idle|stopped) at [\d.]+ s: (\d+) modules compiled \([\d.]+ ms\), (\d+) compiled already, (\d+) failed, (\d+) waiting for their shaders; (\d+) pipelines and (\d+) compute pipelines created \([\d.]+ ms\), (\d+) created already, (\d+) failed)");
    static const QRegularExpression workerLine(R"(kyty_precache: manifest workers=(\d+))");
    static const QRegularExpression cacheSaved(R"(Vulkan pipeline cache: saved ([\d.]+) MB)");
    if (const auto offset = line.indexOf(prefix); offset >= 0) {
        const auto obj = QJsonDocument::fromJson(line.mid(offset + prefix.size()).toUtf8()).object();
        const std::array<QString, 3> names{"compute", "graphics", "pipelines"};
        auto observed = category;
        for (size_t i = 0; i < names.size(); ++i) {
            const auto values = obj.value(names[i]).toArray();
            if (values.size() != 2 || values[0].toInteger(-1) < 0 || values[1].toInteger(-1) < 0)
                return;
            observed[i].done = values[0].toInteger();
            observed[i].total = values[1].toInteger();
        }
        category = observed;
        structured = true;
        running = obj.value("running").toInt(-1);
        workers = obj.value("workers").toInt(-1);
        failures = obj.value("failures").toInt();
        cores = obj.value("system_cores").toInt(-1);
        processRam = obj.value("process_ram").toInteger(-1);
        systemCpu = obj.value("system_cpu").toDouble(-1);
        processCpu = obj.value("process_cpu").toDouble(-1);
        memoryPaused = obj.value("memory_paused").toBool();
        if (!stopping)
            status = memoryPaused ? "Paused for memory" : (obj.value("scanning").toBool() ? "Scanning" : "Cooking");
        modules.total = category[0].total + category[1].total;
        pipelines.total = category[2].total;
        update(category[0].done + category[1].done, category[2].done);
    } else if (const auto match = tick.match(line); match.hasMatch()) {
        const auto queued = match.captured(2).toLongLong();
        category[0].queued = match.captured(3).toLongLong();
        category[1].queued = std::max<qint64>(0, queued - category[0].queued);
        category[2].queued = match.captured(4).toLongLong();
        if (!structured) {
            running = match.captured(5).toInt();
            status = match.captured(6).toInt() ? "Scanning" : "Cooking";
            update(match.captured(7).toLongLong(), match.captured(8).toLongLong());
        }
    } else if (const auto match = manifest.match(line); match.hasMatch()) {
        if (!structured) {
            modules.total = match.captured(2).toLongLong();
            pipelines.total = match.captured(4).toLongLong();
            update(match.captured(1).toLongLong(), match.captured(3).toLongLong());
        }
    } else if (const auto match = summary.match(line); match.hasMatch()) {
        const auto record = [&match](int i) { return match.captured(i).toLongLong(); };
        failures = std::max(failures, static_cast<int>(record(4) + record(9)));
        missing = static_cast<int>(record(5));
        update(record(2) + record(3) + record(4), record(6) + record(7) + record(8) + record(9));
        if (!structured) {
            if (match.captured(1) == "idle") {
                if (modules.total < 0)
                    modules.total = modules.done + missing;
                if (pipelines.total < 0)
                    pipelines.total = pipelines.done;
            }
        }
    } else if (const auto match = workerLine.match(line); match.hasMatch()) {
        workers = match.captured(1).toInt();
    } else if (const auto match = cacheSaved.match(line); match.hasMatch()) {
        addEvent(QString("Vulkan cache saved · %1 MB").arg(match.captured(1)));
    } else if (line.contains("kyty_precache: saved after")) {
        addEvent("Cooker reached its save step");
    } else if (line.contains("kyty_precache: stop requested")) {
        stopping = true;
        status = "Saving";
    } else if (const auto offset = line.indexOf("kyty_precache: GPU "); offset >= 0) {
        device = line.mid(offset + 19).section(", store ", 0, 0);
    }
}

void CookState::finish(JobResult result)
{
    terminalTime = elapsed();
    if (result.crashed)
        status = "Interrupted";
    else if (stopping && (result.code == 0 || result.code == 124))
        status = "Stopped early";
    else if (result.code == 0 && !failures && !missing)
        status = "Cook finished";
    else if (result.code == 124 && terminalTime >= timeLimit && !failures)
        status = "Time limit reached";
    else if (result.code == 0 || result.code == 124)
        status = "Incomplete";
    else
        status = "Cook failed";
}

ThroughputChart::ThroughputChart(QWidget* parent) : QWidget(parent)
{
    setMinimumHeight(124);
    setAccessibleName("Shader modules and pipelines processed per minute");
}

void ThroughputChart::points(QVector<RateSample> history, double elapsed)
{
    samples_ = std::move(history);
    elapsed_ = elapsed;
    update();
}

int ThroughputChart::span() const
{
    return std::clamp(static_cast<int>(std::ceil(elapsed_ / 60)) * 60, 60, 1800);
}

void ThroughputChart::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF plot = QRectF(rect()).adjusted(49, 9, -9, -25);
    const auto window = span();
    struct Point { double elapsed; std::array<double, 2> values; };
    QVector<Point> points;
    double maximum = 10;
    for (qsizetype i = 1; i < samples_.size(); ++i) {
        const auto& older = samples_[i - 1];
        const auto& newer = samples_[i];
        if (newer.at < elapsed_ - window)
            continue;
        const auto interval = std::max(1.0, newer.at - older.at);
        const auto a = 60 * (newer.modules - older.modules) / interval;
        const auto b = 60 * (newer.pipelines - older.pipelines) / interval;
        maximum = std::max({maximum, a, b});
        points.append(Point{newer.at, {a, b}});
    }
    const QColor grid("#27272F");
    const QColor tick("#A1A1AA");
    for (const auto fraction : {0.0, .5, 1.0}) {
        const auto y = plot.bottom() - plot.height() * fraction;
        painter.setPen(grid);
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter.setPen(tick);
        painter.drawText(QRectF(0, y - 10, 43, 20), Qt::AlignVCenter | Qt::AlignRight,
                         number(qRound(maximum * fraction)));
    }
    painter.setPen(tick);
    const auto from = QString("−%1 min").arg(window / 60);
    painter.drawText(QRectF(plot.left(), plot.bottom() + 6, 90, 17), Qt::AlignLeft, from);
    painter.drawText(QRectF(plot.right() - 70, plot.bottom() + 6, 70, 17), Qt::AlignRight, "Now");
    painter.save();
    painter.setClipRect(plot.adjusted(-1, -1, 1, 1));
    const std::array<QColor, 2> ink{moduleInk, pipelineInk};
    for (size_t series = 0; series < ink.size(); ++series) {
        QPolygonF path;
        for (const auto& point : points) {
            const double x = plot.right() - ((elapsed_ - point.elapsed) / window) * plot.width();
            const double y = plot.bottom() - point.values[series] / maximum * plot.height();
            path.append({x, y});
        }
        painter.setPen(QPen(ink[series], 1.75, series == 0 ? Qt::SolidLine : Qt::DashLine));
        if (path.size() > 1)
            painter.drawPolyline(path);
        else if (!path.isEmpty())
            painter.drawPoint(path.front());
    }
    painter.restore();
}

Dashboard::Dashboard(QWidget* parent) : QWidget(parent)
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(13);

    const auto hero = panel();
    game_ = text({}, "panelTitle", true);
    state_ = text("Idle", "badge");
    hero.header->addWidget(game_, 1);
    hero.header->addWidget(state_);
    auto* figures = new QHBoxLayout;
    figures->setSpacing(18);
    percent_ = text({}, "bigNumber", true);
    figures->addWidget(percent_, 1);
    const std::array<QString, 3> names{"Time left", "Ends at", "Elapsed"};
    for (size_t i = 0; i < names.size(); ++i) {
        auto* group = new QWidget;
        auto* column = new QVBoxLayout(group);
        group->setMinimumWidth(94);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(2);
        column->addStretch();
        column->addWidget(text(names[i], "panelDetail"));
        timing_[i] = text("—", "metricSmall");
        column->addWidget(timing_[i]);
        timingBox_[i] = group;
        figures->addWidget(group);
    }
    hero.body->addLayout(figures);
    overall_ = progressBar("overall");
    overall_->setFixedHeight(12);
    hero.body->addWidget(overall_);
    progressText_ = text({}, "muted", true);
    hero.body->addWidget(progressText_);
    root->addWidget(hero.widget);

    auto* grid = new QGridLayout;
    grid->setSpacing(13);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    const auto categories = panel("By category");
    const std::array<QString, 3> titles{"Compute shaders", "Graphics shaders", "Pipelines"};
    const std::array<QString, 3> roles{"blue", "green", "orange"};
    const std::array<QString, 3> bars{"modules", "graphics", "pipelines"};
    for (size_t i = 0; i < titles.size(); ++i) {
        auto* row = new QHBoxLayout;
        row->setSpacing(7);
        row->addWidget(text("●", roles[i]));
        row->addWidget(text(titles[i]), 1);
        counts_[i] = text("—", "metricSmall");
        row->addWidget(counts_[i]);
        categories.body->addLayout(row);
        bars_[i] = progressBar(bars[i]);
        categories.body->addWidget(bars_[i]);
    }
    totals_ = text({}, "panelDetail", true);
    categories.body->addWidget(totals_);
    categories.body->addStretch();
    grid->addWidget(categories.widget, 0, 0);

    const auto throughput = panel("Throughput");
    span_ = text({}, "panelDetail");
    throughput.header->addWidget(span_);
    auto* legend = new QHBoxLayout;
    moduleRate_ = text({}, "blue");
    pipelineRate_ = text({}, "orange");
    legend->addWidget(moduleRate_);
    legend->addWidget(pipelineRate_);
    legend->addStretch();
    throughput.body->addLayout(legend);
    chart_ = new ThroughputChart;
    throughput.body->addWidget(chart_, 1);
    ratesEmpty_ = text("Rates appear after the cooker reports progress.", "panelDetail", true);
    throughput.body->addWidget(ratesEmpty_);
    throughput.body->addStretch();
    grid->addWidget(throughput.widget, 0, 1);

    const auto live = panel("Live");
    running_ = text({}, "metric");
    memory_ = text({}, "panelDetail", true);
    cpu_ = text({}, "panelDetail", true);
    memoryBar_ = progressBar();
    device_ = text({}, "panelDetail", true);
    live.body->addWidget(running_);
    live.body->addWidget(memory_);
    live.body->addWidget(memoryBar_);
    live.body->addWidget(cpu_);
    live.body->addWidget(device_);
    live.body->addStretch();
    grid->addWidget(live.widget, 1, 0);

    const auto activity = panel("Latest activity");
    events_ = text({}, "panelDetail", true);
    milestones_ = text({}, "green", true);
    issues_ = text({}, "failure", true);
    activity.body->addWidget(events_);
    activity.body->addWidget(milestones_);
    activity.body->addWidget(issues_);
    activity.body->addStretch();
    grid->addWidget(activity.widget, 1, 1);
    root->addLayout(grid);
    root->addStretch();
}

void Dashboard::display(const Game* game, const CookState* progress, const QString& prerequisite)
{
    game_->setText(game ? game->name : "Select a game");
    const bool active = progress != nullptr;
    const auto currentStatus = active ? progress->status : QStringLiteral("Idle");
    state_->setText(currentStatus);
    auto tone = active ? "running" : "neutral";
    if (currentStatus == "Interrupted" || currentStatus == "Cook failed")
        tone = "error";
    else if (currentStatus == "Incomplete" || currentStatus == "Stopped early" || currentStatus == "Time limit reached" ||
             currentStatus == "Paused for memory")
        tone = "warning";
    else if (currentStatus == "Cook finished")
        tone = "success";
    if (state_->property("tone").toString() != tone) {
        state_->setProperty("tone", tone);
        state_->style()->unpolish(state_);
        state_->style()->polish(state_);
    }
    const auto total = active ? progress->total() : 0;
    const auto done = active ? progress->done() : 0;
    const auto percent = fraction(done, total);
    percent_->setStyleSheet(active ? QString() : QStringLiteral("font-size: 24px;"));
    percent_->setText(active ? (total ? QString("%1%").arg(qRound(100 * percent)) : "Scanning") :
                      (game ? (prerequisite.isEmpty() ? "Ready to prepare" : "Precook unavailable") : "No game selected"));
    const auto rates = active ? progress->rate() : std::array<double, 2>{0.0, 0.0};
    const auto rate = rates[0] + rates[1];
    const auto eta = active && progress->terminalTime < 0 && total > done && rate > 0
        ? (total - done) * 60 / rate : 0;
    for (auto* box : timingBox_)
        box->setVisible(active);
    timing_[0]->setText(eta ? duration(eta) : "—");
    timing_[1]->setText(eta ? QDateTime::currentDateTime().addSecs(qRound64(eta)).toString("HH:mm") : "—");
    timing_[2]->setText(active ? duration(progress->elapsed()) : QString());
    overall_->setValue(qRound(1000 * percent));
    progressText_->setText(active ? QString("%1%2 processed  ·  %3/min").arg(number(done),
                           total ? " of " + number(total) : QString(), number(qRound(rate))) :
                           (game ? (prerequisite.isEmpty() ? "Shader data is available for this game." : prerequisite) :
                                   "Choose a game from the library."));

    for (size_t i = 0; i < counts_.size(); ++i) {
        const auto data = active ? progress->category[i] : Counts{};
        counts_[i]->setText(data.total >= 0 ? QString("%1 / %2").arg(number(data.done), number(data.total))
                                           : (data.queued >= 0 ? number(data.queued) + " queued" : "—"));
        bars_[i]->setValue(qRound(1000 * fraction(data.done, data.total)));
    }
    totals_->setVisible(active && !progress->structured);
    if (active && !progress->structured)
        totals_->setText(QString("%1 modules  ·  %2 pipelines processed")
                         .arg(number(progress->modules.done), number(progress->pipelines.done)));

    const bool haveRates = active && progress->history.size() >= 2;
    if (haveRates)
        chart_->points(progress->history, progress->elapsed());
    chart_->setVisible(haveRates);
    span_->setVisible(haveRates);
    span_->setText(QString("Last %1 min").arg(chart_->span() / 60));
    ratesEmpty_->setVisible(!haveRates);
    moduleRate_->setVisible(haveRates);
    pipelineRate_->setVisible(haveRates);
    moduleRate_->setText(QString("● Modules %1/min").arg(number(qRound(rates[0]))));
    pipelineRate_->setText(QString("● Pipelines %1/min").arg(number(qRound(rates[1]))));

    const bool live = active && progress->terminalTime < 0;
    running_->setText(!live ? "No active precook" : progress->running < 0 ? "Starting" :
                      QString("%1 compiling").arg(progress->running));
    const auto [available, ram] = memoryUsage();
    memory_->setVisible(ram > 0);
    memoryBar_->setVisible(ram > 0);
    auto memoryLine = QString("RAM %1 GiB free").arg(available / 1073741824.0, 0, 'f', 1);
    if (live && progress->processRam > 0)
        memoryLine += QString("  ·  precook %1 GiB").arg(progress->processRam / 1073741824.0, 0, 'f', 1);
    memory_->setText(memoryLine);
    memoryBar_->setValue(ram ? qRound(1000 * (ram - available) / static_cast<double>(ram)) : 0);
    cpu_->setVisible(live && progress->systemCpu >= 0);
    if (live && progress->systemCpu >= 0) {
        auto cpuLine = QString("CPU %1%").arg(progress->systemCpu, 0, 'f', 1);
        if (progress->cores > 0)
            cpuLine += QString("  ·  %1 logical cores").arg(progress->cores);
        if (progress->processCpu >= 0)
            cpuLine += QString("  ·  precook %1%").arg(progress->processCpu, 0, 'f', 1);
        cpu_->setText(cpuLine);
    }
    QStringList details;
    if (active && !progress->device.isEmpty())
        details.append(progress->device);
    if (active && progress->workers >= 0)
        details.append(QString("%1 manifest workers").arg(progress->workers));
    device_->setText(details.join("  ·  "));
    device_->setVisible(!details.isEmpty());
    events_->setText(active && !progress->events.isEmpty() ? progress->events.join('\n') : "No cook events yet.");
    QStringList checkpoints;
    if (percent >= .5)
        checkpoints.append("✓ Half of the reported work processed");
    if (percent >= .9)
        checkpoints.append("✓ 90% of the reported work processed");
    milestones_->setText(checkpoints.join('\n'));
    milestones_->setVisible(!checkpoints.isEmpty());
    const bool hasIssues = active && (progress->failures || progress->missing);
    if (hasIssues)
        issues_->setText(QString("%1 failed  ·  %2 waiting for code").arg(progress->failures).arg(progress->missing));
    issues_->setVisible(hasIssues);
}

} // namespace launcher
