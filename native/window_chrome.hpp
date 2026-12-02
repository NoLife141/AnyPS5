#pragma once

#include <QAbstractButton>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QString>
#include <Qt>

class QHBoxLayout;
class QMainWindow;
class QPainter;
class QWidget;

namespace launcher {

enum class WindowButtonKind
{
    Minimize,
    Maximize,
    Close
};

struct ButtonLayout
{
    QList<WindowButtonKind> left;
    QList<WindowButtonKind> right;
};

ButtonLayout parseButtonLayout(const QString& specification);
ButtonLayout desktopButtonLayout();
Qt::Edges hitTestResizeEdges(const QRect& bounds, const QPoint& position, int edgeSize = 6, int cornerSize = 12);

class WindowButton : public QAbstractButton
{
public:
    explicit WindowButton(WindowButtonKind kind, QWidget* parent = nullptr);

    WindowButtonKind kind() const;
    bool maximized() const;
    void setMaximized(bool maximized);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void syncAccessibility();

    WindowButtonKind kind_;
    bool maximized_ = false;
    bool hovered_ = false;
};

class WindowChrome : public QObject
{
public:
    WindowChrome(QMainWindow& window, QWidget& headerBar, QHBoxLayout& leftSlot, QHBoxLayout& rightSlot,
                 const ButtonLayout& layout = desktopButtonLayout());
    ~WindowChrome() override;

    bool rounded() const;
    int cornerRadius() const;
    void paintBackdrop(QPainter& painter) const;
    void syncState();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool isSquareState() const;
    bool inHeaderDragArea(QWidget* target) const;
    void updateCursor(const QPoint& pos);
    void toggleMaximize();
    void showWindowMenu(const QPoint& globalPos);

    QMainWindow& window_;
    QWidget& headerBar_;
    QWidget* borderOverlay_ = nullptr;
    QList<WindowButton*> buttons_;
    QList<WindowButton*> maximizeButtons_;
    QPoint dragOrigin_;
    bool dragCandidate_ = false;
    bool rounded_ = true;
    Qt::CursorShape activeCursor_ = Qt::ArrowCursor;
    bool cursorOverridden_ = false;
};

}
