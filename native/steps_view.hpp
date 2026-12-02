#pragma once

#include "runstate.hpp"

#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QTimer>
#include <QTreeWidget>
#include <QWidget>

namespace launcher {

QString elapsedText(qint64 ms);

struct StepsPage
{
    QString heading;
    QStringList facts;
    QString banner;
    QString problem;
    RunStatus run;
};

class StepsView : public QWidget
{
public:
    explicit StepsView(QWidget* parent = nullptr);
    void display(const StepsPage& page);
    void tail();

private:
    void showLog(int step);

    RunStatus run_;
    QLabel* game_;
    QLabel* banner_;
    QLabel* facts_;
    QLabel* hint_;
    QTreeWidget* list_;
    QLabel* total_;
    QProgressBar* bar_;
    QLabel* progress_;
    QLabel* logTitle_;
    QPlainTextEdit* log_;
    QTimer clock_;
    QString tailPath_;
    qint64 tailPos_ = 0;
    int shown_ = -1;
    bool follow_ = true;
};

} // namespace launcher
