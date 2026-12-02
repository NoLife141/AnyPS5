#include "steps_view.hpp"

#include "components.hpp"
#include "precook.hpp"

#include <QDir>
#include <QLocale>
#include <QScrollBar>
#include <QHeaderView>
#include <QTimer>
#include <QVBoxLayout>

namespace launcher {
namespace {

QColor ink(const QString& state)
{
    if (state == "running") return QColor("#818CF8");
    if (state == "done") return QColor("#34D399");
    if (state == "failed") return QColor("#F87171");
    if (state == "skipped") return QColor("#A1A1AA");
    return QColor("#71717A");
}

QString label(const QString& state)
{
    if (state == "running") return "Running";
    if (state == "done") return "Done";
    if (state == "failed") return "Failed";
    if (state == "skipped") return "Skipped";
    return "Pending";
}

QString eta(qint64 seconds)
{
    if (seconds < 90)
        return "less than 2 min";
    if (seconds < 5400)
        return QString("about %1 min").arg((seconds + 30) / 60);
    return QString("about %1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60, 2, 10, QChar('0'));
}

} // namespace

QString elapsedText(qint64 ms)
{
    const auto seconds = std::max<qint64>(0, ms / 1000);
    if (seconds >= 3600)
        return QString("%1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60, 2, 10, QChar('0'));
    if (seconds >= 60)
        return QString("%1 min %2 s").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
    return QString("%1 s").arg(seconds);
}

StepsView::StepsView(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);

    const auto summary = panel();
    game_ = text({}, "panelTitle", true);
    summary.header->addWidget(game_, 1);
    banner_ = text({}, "notice", true);
    summary.body->addWidget(banner_);
    facts_ = text({}, "muted", true);
    facts_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary.body->addWidget(facts_);
    hint_ = text({}, "warning", true);
    hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary.body->addWidget(hint_);
    layout->addWidget(summary.widget);

    const auto steps = panel("Steps");
    total_ = text({}, "metricSmall");
    steps.header->addWidget(total_, 0, Qt::AlignRight);
    list_ = new QTreeWidget;
    list_->setObjectName("steps");
    list_->setColumnCount(5);
    list_->setHeaderLabels({"#", "Step", "State", "Time", "Detail"});
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list_->setTextElideMode(Qt::ElideRight);
    list_->header()->setStretchLastSection(true);
    list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    for (const auto& step : precook::steps()) {
        auto* row = new QTreeWidgetItem(list_);
        row->setText(0, QString::number(list_->indexOfTopLevelItem(row) + 1));
        row->setText(1, step.title);
        row->setText(2, label("pending"));
    }
    list_->setMinimumHeight(list_->sizeHintForRow(0) * 9 + list_->header()->sizeHint().height() + 8);
    steps.body->addWidget(list_);
    bar_ = new QProgressBar;
    bar_->setObjectName("overall");
    bar_->setTextVisible(false);
    bar_->setFixedHeight(8);
    bar_->setRange(0, 1000);
    steps.body->addWidget(bar_);
    progress_ = text({}, "muted", true);
    steps.body->addWidget(progress_);
    connect(list_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        const auto index = list_->indexOfTopLevelItem(item);
        follow_ = index == run_.current;
        showLog(index);
    });
    layout->addWidget(steps.widget);

    const auto output = panel();
    logTitle_ = text("Log", "panelTitle");
    output.header->addWidget(logTitle_, 1);
    log_ = new QPlainTextEdit;
    log_->setObjectName("log");
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(4000);
    log_->setLineWrapMode(QPlainTextEdit::NoWrap);
    log_->setMinimumHeight(220);
    output.body->addWidget(log_, 1);
    layout->addWidget(output.widget, 1);
    connect(&clock_, &QTimer::timeout, this, [this] { tail(); });
    clock_.start(500);
}

void StepsView::showLog(int step)
{
    shown_ = step;
    tailPos_ = 0;
    tailPath_.clear();
    log_->clear();
    if (step < 0 || step >= run_.steps.size()) {
        logTitle_->setText("Log");
        return;
    }
    const auto& entry = run_.steps[step];
    logTitle_->setText(QString("Log  ·  step %1, %2").arg(step + 1).arg(entry.title));
    list_->setCurrentItem(list_->topLevelItem(step));
    tailPath_ = entry.logFile;
    tail();
    log_->moveCursor(QTextCursor::End);
}

void StepsView::tail()
{
    if (tailPath_.isEmpty())
        return;
    QFile file(tailPath_);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const auto size = file.size();
    constexpr qint64 window = 256 * 1024;
    if (size < tailPos_) {
        tailPos_ = 0;
        log_->clear();
    }
    const bool first = tailPos_ == 0 && log_->document()->isEmpty();
    auto from = tailPos_;
    if (first && size > window)
        from = size - window;
    if (size == from)
        return;
    file.seek(from);
    auto data = file.read(size - from);
    if (first && from > 0) {
        const auto newline = data.indexOf('\n');
        data = newline >= 0 ? data.mid(newline + 1) : QByteArray();
    }
    const auto end = data.lastIndexOf('\n');
    if (end < 0) {
        if (size - from > 65536) {
            tailPos_ = size;
            log_->appendPlainText(QString::fromUtf8(data));
        }
        return;
    }
    tailPos_ = from + end + 1;
    if (first && data.mid(0, end).isEmpty()) {
        return;
    }
    const bool bottom = log_->verticalScrollBar()->value() >= log_->verticalScrollBar()->maximum() - 4;
    log_->appendPlainText(QString::fromUtf8(data.left(end)));
    if (bottom || first)
        log_->verticalScrollBar()->setValue(log_->verticalScrollBar()->maximum());
}

void StepsView::display(const StepsPage& page)
{
    const bool other = page.run.stem != run_.stem || page.run.pid != run_.pid || page.run.startedAt != run_.startedAt;
    run_ = page.run;
    if (run_.steps.isEmpty()) {
        for (const auto& step : precook::steps()) {
            RunStep row;
            row.id = step.id;
            row.title = step.title;
            run_.steps.append(row);
        }
    }
    if (other) {
        follow_ = true;
        shown_ = -1;
        tailPath_.clear();
        log_->clear();
        logTitle_->setText("Log");
    }
    game_->setText(page.heading);
    banner_->setText(page.banner);
    banner_->setVisible(!page.banner.isEmpty());
    facts_->setText(page.facts.join("\n"));
    facts_->setVisible(!page.facts.isEmpty());
    hint_->setText(page.problem);
    hint_->setVisible(!page.problem.isEmpty());
    int done = 0;
    int skipped = 0;
    for (int i = 0; i < run_.steps.size() && i < list_->topLevelItemCount(); ++i) {
        const auto& step = run_.steps[i];
        auto* row = list_->topLevelItem(i);
        row->setText(1, step.title);
        row->setText(2, label(step.state));
        row->setForeground(2, ink(step.state));
        row->setText(3, step.state == "pending" && !step.elapsedMs ? QString() : elapsedText(step.elapsedMs));
        row->setText(4, step.detail);
        row->setToolTip(4, step.detail);
        done += step.state == "done";
        skipped += step.state == "skipped";
    }
    const bool any = done || skipped || run_.totalMs() > 0;
    total_->setText(any ? QString("Total %1  ·  %2 done  ·  %3 skipped").arg(elapsedText(run_.totalMs())).arg(done).arg(skipped) : QString());
    const bool bar = run_.progress.valid() && run_.current >= 0;
    bar_->setVisible(bar);
    progress_->setVisible(bar);
    if (bar) {
        const auto fraction = double(run_.progress.done) / double(run_.progress.total);
        bar_->setValue(int(std::min(0.999, fraction) * 1000));
        auto text = QString("%1 / %2 %3  ·  %4 %")
                        .arg(QLocale().toString(run_.progress.done), QLocale().toString(run_.progress.total), run_.progress.unit)
                        .arg(int(fraction * 100));
        if (run_.progress.etaSeconds >= 0)
            text += "  ·  " + eta(run_.progress.etaSeconds) + " left";
        progress_->setText(text);
    }
    if (follow_ && run_.current >= 0 && run_.current != shown_) {
        showLog(run_.current);
    } else if (shown_ < 0 || (shown_ >= 0 && shown_ < run_.steps.size() && run_.steps[shown_].logFile != tailPath_)) {
        int last = shown_;
        if (shown_ < 0)
            for (int i = 0; i < run_.steps.size(); ++i)
                if (!run_.steps[i].logFile.isEmpty())
                    last = i;
        if (last >= 0)
            showLog(last);
    }
}

} // namespace launcher
