#include "window_chrome.hpp"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QStatusBar>
#include <QTest>
#include <QVBoxLayout>

using namespace launcher;

class WindowChromeTest : public QObject
{
    Q_OBJECT

private slots:
    void parsesGnomeButtonLayouts()
    {
        const auto right = parseButtonLayout("':minimize,maximize,close'");
        QVERIFY(right.left.isEmpty());
        QCOMPARE(right.right, (QList<WindowButtonKind>{WindowButtonKind::Minimize, WindowButtonKind::Maximize, WindowButtonKind::Close}));

        const auto left = parseButtonLayout("'close,minimize,maximize:'");
        QCOMPARE(left.left, (QList<WindowButtonKind>{WindowButtonKind::Close, WindowButtonKind::Minimize, WindowButtonKind::Maximize}));
        QVERIFY(left.right.isEmpty());

        const auto classic = parseButtonLayout("appmenu:close");
        QVERIFY(classic.left.isEmpty());
        QCOMPARE(classic.right, (QList<WindowButtonKind>{WindowButtonKind::Close}));

        const auto split = parseButtonLayout("close,spacer:minimize,maximize,close");
        QCOMPARE(split.left, (QList<WindowButtonKind>{WindowButtonKind::Close}));
        QCOMPARE(split.right, (QList<WindowButtonKind>{WindowButtonKind::Minimize, WindowButtonKind::Maximize}));

        const auto noColon = parseButtonLayout("minimize,close");
        QCOMPARE(noColon.left, (QList<WindowButtonKind>{WindowButtonKind::Minimize, WindowButtonKind::Close}));
        QVERIFY(noColon.right.isEmpty());
    }

    void hitTestsEdgesAndCorners()
    {
        const QRect box(0, 0, 1000, 700);
        QCOMPARE(hitTestResizeEdges(box, {0, 350}), Qt::Edges(Qt::LeftEdge));
        QCOMPARE(hitTestResizeEdges(box, {998, 350}), Qt::Edges(Qt::RightEdge));
        QCOMPARE(hitTestResizeEdges(box, {500, 2}), Qt::Edges(Qt::TopEdge));
        QCOMPARE(hitTestResizeEdges(box, {500, 697}), Qt::Edges(Qt::BottomEdge));
        QCOMPARE(hitTestResizeEdges(box, {2, 10}), Qt::Edges(Qt::TopEdge | Qt::LeftEdge));
        QCOMPARE(hitTestResizeEdges(box, {997, 8}), Qt::Edges(Qt::TopEdge | Qt::RightEdge));
        QCOMPARE(hitTestResizeEdges(box, {10, 697}), Qt::Edges(Qt::BottomEdge | Qt::LeftEdge));
        QCOMPARE(hitTestResizeEdges(box, {995, 695}), Qt::Edges(Qt::BottomEdge | Qt::RightEdge));
        QCOMPARE(hitTestResizeEdges(box, {10, 10}), Qt::Edges());
        QCOMPARE(hitTestResizeEdges(box, {500, 350}), Qt::Edges());
        QCOMPARE(hitTestResizeEdges(box, {-1, 10}), Qt::Edges());
    }

    void windowButtonAccessibilityAndRestoreState()
    {
        WindowButton minimize(WindowButtonKind::Minimize);
        QCOMPARE(minimize.accessibleName(), QString("Minimize"));
        QCOMPARE(minimize.size(), QSize(24, 24));

        WindowButton maximize(WindowButtonKind::Maximize);
        QCOMPARE(maximize.accessibleName(), QString("Maximize"));
        QVERIFY(!maximize.maximized());
        maximize.setMaximized(true);
        QVERIFY(maximize.maximized());
        QCOMPARE(maximize.accessibleName(), QString("Restore"));

        WindowButton close(WindowButtonKind::Close);
        QCOMPARE(close.accessibleName(), QString("Close"));
    }

    void placesButtonsAndTogglesRoundedOnMaximize()
    {
        QMainWindow window;
        window.resize(1024, 700);
        auto* root = new QWidget;
        auto* rootLayout = new QVBoxLayout(root);
        auto* header = new QFrame;
        auto* headerLayout = new QHBoxLayout(header);
        auto* leftSlot = new QHBoxLayout;
        auto* rightSlot = new QHBoxLayout;
        headerLayout->addLayout(leftSlot);
        headerLayout->addStretch();
        headerLayout->addLayout(rightSlot);
        rootLayout->addWidget(header);
        rootLayout->addStretch();
        window.setCentralWidget(root);

        const auto spec = parseButtonLayout("close:minimize,maximize");
        WindowChrome chrome(window, *header, *leftSlot, *rightSlot, spec);
        QVERIFY(window.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(window.testAttribute(Qt::WA_TranslucentBackground));
        QVERIFY(chrome.rounded());
        QCOMPARE(chrome.cornerRadius(), 12);
        QVERIFY(header->property("rounded").toBool());
        QVERIFY(window.statusBar()->property("rounded").toBool());

        auto* leftBtn = dynamic_cast<WindowButton*>(leftSlot->itemAt(0)->widget());
        QVERIFY(leftBtn);
        QCOMPARE(leftBtn->kind(), WindowButtonKind::Close);

        QList<WindowButtonKind> rightKinds;
        for (int i = 0; i < rightSlot->count(); ++i) {
            if (auto* btn = dynamic_cast<WindowButton*>(rightSlot->itemAt(i)->widget()))
                rightKinds.append(btn->kind());
        }
        QCOMPARE(rightKinds, (QList<WindowButtonKind>{WindowButtonKind::Minimize, WindowButtonKind::Maximize}));

        window.setWindowState(Qt::WindowMaximized);
        chrome.syncState();
        QVERIFY(!chrome.rounded());
        QCOMPARE(chrome.cornerRadius(), 0);
        QVERIFY(!header->property("rounded").toBool());
        QVERIFY(!window.statusBar()->property("rounded").toBool());

        window.setWindowState(Qt::WindowNoState);
        chrome.syncState();
        QVERIFY(chrome.rounded());
        QCOMPARE(chrome.cornerRadius(), 12);
    }
};

QTEST_MAIN(WindowChromeTest)
#include "window_chrome_test.moc"
