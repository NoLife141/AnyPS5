#pragma once

#include "core.hpp"
#include "jobs.hpp"

#include <QColor>
#include <QElapsedTimer>
#include <QLabel>
#include <QProgressBar>
#include <QVector>
#include <QWidget>

#include <array>

namespace launcher {

struct Counts { qint64 done = 0; qint64 total = -1; qint64 queued = -1; };
struct RateSample { double at; qint64 modules; qint64 pipelines; };

struct CookState
{
    QString gameId;
    QString status;
    QString device;
    std::array<Counts, 3> category{};
    Counts modules;
    Counts pipelines;
    QVector<RateSample> history;
    QStringList events;
    QElapsedTimer clock;
    double terminalTime = -1;
    int running = -1;
    int workers = -1;
    int failures = 0;
    int missing = 0;
    int timeLimit = 3600;
    int cores = -1;
    qint64 processRam = -1;
    double systemCpu = -1;
    double processCpu = -1;
    bool structured = false;
    bool stopping = false;
    bool memoryPaused = false;

    void start(const QString& id, int seconds);
    void feed(const QString& line);
    void finish(JobResult result);
    double elapsed() const;
    qint64 done() const;
    qint64 total() const;
    std::array<double, 2> rate() const;

private:
    void update(qint64 modulesDone, qint64 pipelinesDone);
    void addEvent(const QString& line);
};

class ThroughputChart : public QWidget
{
public:
    explicit ThroughputChart(QWidget* parent = nullptr);
    void points(QVector<RateSample> samples, double elapsed);
    int span() const;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVector<RateSample> samples_;
    double elapsed_ = 0;
};

class Dashboard : public QWidget
{
public:
    explicit Dashboard(QWidget* parent = nullptr);
    void display(const Game* game, const CookState* progress, const QString& prerequisite);

private:
    QLabel* game_;
    QLabel* state_;
    QLabel* percent_;
    QLabel* progressText_;
    QProgressBar* overall_;
    std::array<QWidget*, 3> timingBox_{};
    std::array<QLabel*, 3> timing_{};
    std::array<QLabel*, 3> counts_{};
    std::array<QProgressBar*, 3> bars_{};
    QLabel* totals_;
    QLabel* span_;
    QLabel* moduleRate_;
    QLabel* pipelineRate_;
    QLabel* ratesEmpty_;
    ThroughputChart* chart_;
    QLabel* running_;
    QLabel* memory_;
    QLabel* cpu_;
    QProgressBar* memoryBar_;
    QLabel* device_;
    QLabel* events_;
    QLabel* milestones_;
    QLabel* issues_;
};

} // namespace launcher
