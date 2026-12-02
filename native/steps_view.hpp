#pragma once

#include "runstate.hpp"
#include "shader_summary.hpp"

#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QGridLayout>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

#include <array>

namespace launcher {

QString elapsedText(qint64 ms);

struct StepsPage
{
    QString heading;
    QString origin;
    QStringList facts;
    QString banner;
    QString problem;
    RunStatus run;
    ShaderSummary summary;
};

class Elided : public QLabel
{
public:
    explicit Elided(const QString& role = {}, QWidget* parent = nullptr);
    void setFull(const QString& text);
    QString full() const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void fit();

    QString full_;
};

class PhaseIcon : public QWidget
{
public:
    explicit PhaseIcon(QWidget* parent = nullptr);
    void setState(PhaseState state);
    void turn();
    PhaseState state() const;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    PhaseState state_ = PhaseState::Waiting;
    int angle_ = 0;
};

struct PhaseRow
{
    PhaseIcon* icon;
    QLabel* title;
    QLabel* detail;
    QLabel* note;
};

class StepsView : public QWidget
{
public:
    explicit StepsView(QWidget* parent = nullptr);
    void display(const StepsPage& page);
    void setAdvanced(bool advanced);
    void tail();

private:
    void showLog(int step);
    void displaySummary(const StepsPage& page);
    void displaySteps(const StepsPage& page);
    void displayFacts(const StepsPage& page);
    void fitTable();

    RunStatus run_;
    QLabel* name_;
    QLabel* origin_;
    QLabel* headline_;
    QProgressBar* overall_;
    QLabel* sub_;
    QLabel* since_;
    QLabel* problem_;
    std::array<PhaseRow, 4> phases_;
    QWidget* simple_;
    QTabWidget* advanced_;
    QLabel* banner_;
    QGridLayout* facts_;
    QList<std::pair<QLabel*, Elided*>> factRows_;
    QLabel* noFacts_;
    QTreeWidget* list_;
    Elided* total_;
    QProgressBar* bar_;
    Elided* progress_;
    Elided* logTitle_;
    QPushButton* copyLog_;
    QPushButton* openLog_;
    QPlainTextEdit* log_;
    QTimer clock_;
    QTimer spin_;
    QString tailPath_;
    qint64 tailPos_ = 0;
    int shown_ = -1;
    bool follow_ = true;
};

} // namespace launcher
