#include "steps_view.hpp"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFontDatabase>
#include <QScrollBar>
#include <QTest>

using namespace launcher;

namespace {

constexpr int pageWidth = 758;
constexpr int pageHeight = 545;

StepsPage sample(bool longText)
{
    static const QStringList ids{"tool", "stem", "collect", "store", "precook", "recover", "keep", "start", "check"};
    const auto deep = QString("/home/player/") + QString("a-very-long-folder-name-without-spaces/").repeated(longText ? 6 : 0) + "precook-store";
    StepsPage page;
    page.heading = longText ? QString("A Title With A Long Name ").repeated(4) : QString("A Title");
    page.origin = "Started from a terminal";
    page.banner = "Started outside the launcher (pid 4242, anykyty-agent)";
    page.problem = longText ? "The store cannot be written: " + deep : QString();
    auto& run = page.run;
    run.stem = "ABCD10000_01.000.000";
    run.stamp = "0x00000000000abcde";
    run.store = deep;
    run.game = "/home/player/Games/a-title";
    run.runner = "agent";
    run.pid = 4242;
    run.startedAt = QDateTime::currentMSecsSinceEpoch() - 600000;
    run.current = 4;
    run.progress = {26339, 29964, "modules and pipelines", 600};
    for (int i = 0; i < ids.size(); ++i) {
        RunStep step;
        step.id = ids[i];
        step.title = ids[i];
        step.state = i < 4 ? "done" : i == 4 ? "running" : "pending";
        step.elapsedMs = i <= 4 ? 61000 : 0;
        step.detail = longText ? "shared: 16040 shaders, 26003 modules, " + deep : QString("Done");
        run.steps.append(step);
    }
    page.facts = {"Stem  " + run.stem, "Stamp  " + run.stamp, "Store  " + deep, "Game folder  " + run.game};
    SummaryInput input;
    input.run = run;
    input.active = true;
    input.now = QDateTime::currentMSecsSinceEpoch();
    page.summary = summarize(input);
    return page;
}

QStringList shownBars(QWidget& root)
{
    QStringList shown;
    for (auto* bar : root.findChildren<QScrollBar*>()) {
        if (!bar->isVisible())
            continue;
        auto* owner = bar->parentWidget() ? bar->parentWidget()->parentWidget() : nullptr;
        shown.append(QString("%1 %2").arg(bar->orientation() == Qt::Horizontal ? "horizontal" : "vertical",
                                          owner ? owner->objectName() : QString()));
    }
    return shown;
}

void settle(QWidget& view)
{
    for (int i = 0; i < 5; ++i) {
        QApplication::processEvents();
        QTest::qWait(20);
    }
    view.updateGeometry();
    QApplication::processEvents();
}

} // namespace

class StepsViewTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        const auto sans = QFontDatabase::addApplicationFont(":/plex-sans.ttf");
        QFontDatabase::addApplicationFont(":/plex-mono.ttf");
        const auto families = QFontDatabase::applicationFontFamilies(sans);
        if (!families.isEmpty())
            qApp->setFont(QFont(families.front(), 10));
        QFile style(":/style.qss");
        QVERIFY(style.open(QIODevice::ReadOnly));
        qApp->setStyle("Fusion");
        qApp->setStyleSheet(QString::fromUtf8(style.readAll()));
    }

    void simpleFitsWithoutScrolling()
    {
        StepsView view;
        view.display(sample(false));
        view.resize(pageWidth, pageHeight);
        view.show();
        settle(view);
        QVERIFY2(view.minimumSizeHint().height() <= pageHeight, qPrintable(QString::number(view.minimumSizeHint().height())));
        QVERIFY2(view.minimumSizeHint().width() <= pageWidth, qPrintable(QString::number(view.minimumSizeHint().width())));
        QCOMPARE(shownBars(view), QStringList());
    }

    void advancedFitsWithEveryStepShown()
    {
        StepsView view;
        view.setAdvanced(true);
        view.display(sample(false));
        view.resize(pageWidth, pageHeight);
        view.show();
        settle(view);
        view.display(sample(false));
        settle(view);
        QVERIFY2(view.minimumSizeHint().height() <= pageHeight, qPrintable(QString::number(view.minimumSizeHint().height())));
        QCOMPARE(shownBars(view), QStringList());
        auto* steps = view.findChild<QTreeWidget*>("steps");
        QVERIFY(steps);
        QCOMPARE(steps->topLevelItemCount(), 9);
        const auto last = steps->visualItemRect(steps->topLevelItem(8));
        QVERIFY2(last.bottom() <= steps->viewport()->height(), qPrintable(QString("%1 > %2").arg(last.bottom()).arg(steps->viewport()->height())));
    }

    void longTextsNeverWidenThePage()
    {
        StepsView view;
        view.setAdvanced(true);
        view.display(sample(true));
        view.resize(pageWidth, pageHeight);
        view.show();
        settle(view);
        QVERIFY2(view.minimumSizeHint().width() <= pageWidth, qPrintable(QString::number(view.minimumSizeHint().width())));
        QCOMPARE(view.width(), pageWidth);
        auto* tabs = view.findChild<QTabWidget*>("details");
        QVERIFY(tabs);
        for (int tab = 0; tab < tabs->count(); ++tab) {
            tabs->setCurrentIndex(tab);
            settle(view);
            for (const auto& bar : shownBars(view))
                QVERIFY2(!bar.startsWith("horizontal"), qPrintable(tabs->tabText(tab) + ": " + bar));
        }
        bool elided = false;
        for (auto* plain : view.findChildren<QLabel*>())
            if (auto* label = dynamic_cast<Elided*>(plain); label && label->isVisible() && label->full().contains("a-very-long-folder-name")) {
                QVERIFY(label->text() != label->full());
                QCOMPARE(label->toolTip(), label->full());
                elided = true;
            }
        QVERIFY(elided);
    }

    void logWrapsAndOnlyScrollsVertically()
    {
        StepsView view;
        auto* log = view.findChild<QPlainTextEdit*>("log");
        QVERIFY(log);
        QCOMPARE(log->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QCOMPARE(log->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QCOMPARE(log->wordWrapMode(), QTextOption::WrapAtWordBoundaryOrAnywhere);
    }
};

QTEST_MAIN(StepsViewTest)
#include "steps_view_test.moc"
