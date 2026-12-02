#include "window_chrome.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QHoverEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QScreen>
#include <QStatusBar>
#include <QStyle>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace launcher {
namespace {

constexpr int windowCornerRadius = 12;

class FrameBorder final : public QWidget
{
public:
    FrameBorder(QMainWindow& owner, const WindowChrome& chrome)
        : QWidget(&owner), owner_(owner), chrome_(chrome)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        if (!chrome_.rounded())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto edges = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const int alpha = owner_.isActiveWindow() ? 32 : 18;
        painter.setPen(QPen(QColor(255, 255, 255, alpha), 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(edges, chrome_.cornerRadius(), chrome_.cornerRadius());
    }

private:
    QMainWindow& owner_;
    const WindowChrome& chrome_;
};

void appendButtons(const QString& side, QList<WindowButtonKind>& target, QList<WindowButtonKind>& seen)
{
    for (const auto& raw : side.split(',', Qt::SkipEmptyParts)) {
        const auto token = raw.trimmed().toLower();
        WindowButtonKind kind;
        if (token == "minimize")
            kind = WindowButtonKind::Minimize;
        else if (token == "maximize")
            kind = WindowButtonKind::Maximize;
        else if (token == "close")
            kind = WindowButtonKind::Close;
        else
            continue;
        if (!seen.contains(kind)) {
            seen.append(kind);
            target.append(kind);
        }
    }
}

void repolish(QWidget* widget)
{
    if (!widget || !widget->style())
        return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

Qt::CursorShape cursorForEdges(Qt::Edges edges)
{
    if ((edges == (Qt::TopEdge | Qt::LeftEdge)) || (edges == (Qt::BottomEdge | Qt::RightEdge)))
        return Qt::SizeFDiagCursor;
    if ((edges == (Qt::TopEdge | Qt::RightEdge)) || (edges == (Qt::BottomEdge | Qt::LeftEdge)))
        return Qt::SizeBDiagCursor;
    if (edges & (Qt::LeftEdge | Qt::RightEdge))
        return Qt::SizeHorCursor;
    if (edges & (Qt::TopEdge | Qt::BottomEdge))
        return Qt::SizeVerCursor;
    return Qt::ArrowCursor;
}

}

ButtonLayout parseButtonLayout(const QString& specification)
{
    auto clean = specification.trimmed();
    if (clean.size() >= 2 &&
        ((clean.front() == '\'' && clean.back() == '\'') ||
         (clean.front() == '"' && clean.back() == '"'))) {
        clean = clean.mid(1, clean.size() - 2).trimmed();
    }
    ButtonLayout result;
    QList<WindowButtonKind> seen;
    const auto colon = clean.indexOf(':');
    if (colon < 0) {
        appendButtons(clean, result.left, seen);
    } else {
        appendButtons(clean.left(colon), result.left, seen);
        appendButtons(clean.mid(colon + 1), result.right, seen);
    }
    return result;
}

ButtonLayout desktopButtonLayout()
{
    const auto fallback = [] { return parseButtonLayout(QStringLiteral(":minimize,maximize,close")); };
#ifdef Q_OS_LINUX
    QProcess process;
    process.start(QStringLiteral("gsettings"),
                  {QStringLiteral("get"), QStringLiteral("org.gnome.desktop.wm.preferences"), QStringLiteral("button-layout")});
    if (!process.waitForFinished(500) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return fallback();
    const auto output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    if (output.isEmpty())
        return fallback();
    const auto parsed = parseButtonLayout(output);
    if (parsed.left.isEmpty() && parsed.right.isEmpty() && !output.contains(':'))
        return fallback();
    return parsed;
#else
    return fallback();
#endif
}

Qt::Edges hitTestResizeEdges(const QRect& bounds, const QPoint& position, int edgeSize, int cornerSize)
{
    if (!bounds.contains(position))
        return {};
    const int dxLeft = position.x() - bounds.left();
    const int dxRight = bounds.right() - position.x();
    const int dyTop = position.y() - bounds.top();
    const int dyBottom = bounds.bottom() - position.y();
    bool onLeft = dxLeft < edgeSize;
    bool onRight = dxRight < edgeSize;
    bool onTop = dyTop < edgeSize;
    bool onBottom = dyBottom < edgeSize;
    if (onLeft || onRight) {
        if (dyTop < cornerSize)
            onTop = true;
        if (dyBottom < cornerSize)
            onBottom = true;
    }
    if (onTop || onBottom) {
        if (dxLeft < cornerSize)
            onLeft = true;
        if (dxRight < cornerSize)
            onRight = true;
    }
    Qt::Edges edges;
    if (onLeft)
        edges |= Qt::LeftEdge;
    if (onRight)
        edges |= Qt::RightEdge;
    if (onTop)
        edges |= Qt::TopEdge;
    if (onBottom)
        edges |= Qt::BottomEdge;
    return edges;
}

WindowButton::WindowButton(WindowButtonKind kind, QWidget* parent)
    : QAbstractButton(parent), kind_(kind)
{
    setObjectName(QStringLiteral("windowButton"));
    setFixedSize(24, 24);
    setFocusPolicy(Qt::TabFocus);
    setCursor(Qt::ArrowCursor);
    setAttribute(Qt::WA_Hover, true);
    syncAccessibility();
}

WindowButtonKind WindowButton::kind() const
{
    return kind_;
}

bool WindowButton::maximized() const
{
    return maximized_;
}

void WindowButton::setMaximized(bool maximized)
{
    if (maximized_ == maximized)
        return;
    maximized_ = maximized;
    syncAccessibility();
    update();
}

QSize WindowButton::sizeHint() const
{
    return {24, 24};
}

void WindowButton::enterEvent(QEnterEvent* event)
{
    hovered_ = true;
    update();
    QAbstractButton::enterEvent(event);
}

void WindowButton::leaveEvent(QEvent* event)
{
    hovered_ = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void WindowButton::syncAccessibility()
{
    switch (kind_) {
    case WindowButtonKind::Minimize:
        setAccessibleName(QStringLiteral("Minimize"));
        setToolTip(QStringLiteral("Minimize"));
        break;
    case WindowButtonKind::Maximize:
        setAccessibleName(maximized_ ? QStringLiteral("Restore") : QStringLiteral("Maximize"));
        setToolTip(maximized_ ? QStringLiteral("Restore") : QStringLiteral("Maximize"));
        break;
    case WindowButtonKind::Close:
        setAccessibleName(QStringLiteral("Close"));
        setToolTip(QStringLiteral("Close"));
        break;
    }
}

void WindowButton::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool active = !window() || window()->isActiveWindow();
    const QRectF circle = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
    int fillAlpha = active ? 22 : 12;
    if (isDown())
        fillAlpha = 56;
    else if (hovered_)
        fillAlpha = 40;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255, fillAlpha));
    painter.drawEllipse(circle);

    if (hasFocus()) {
        painter.setPen(QPen(QColor("#818CF8"), 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(circle.adjusted(0.5, 0.5, -0.5, -0.5));
    }

    const QColor glyph = active ? QColor(244, 244, 246, 235) : QColor(244, 244, 246, 130);
    const QPointF c = QRectF(rect()).center();
    painter.setBrush(Qt::NoBrush);

    switch (kind_) {
    case WindowButtonKind::Minimize:
        painter.setPen(QPen(glyph, 1.5, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(c.x() - 4.0, c.y() + 2.5), QPointF(c.x() + 4.0, c.y() + 2.5));
        break;
    case WindowButtonKind::Maximize:
        if (!maximized_) {
            painter.setPen(QPen(glyph, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawRoundedRect(QRectF(c.x() - 3.75, c.y() - 3.75, 7.5, 7.5), 1.0, 1.0);
        } else {
            painter.setPen(QPen(glyph, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawRoundedRect(QRectF(c.x() - 4.0, c.y() - 2.0, 6.0, 6.0), 0.8, 0.8);
            QPainterPath back;
            back.moveTo(c.x() - 1.8, c.y() - 2.0);
            back.lineTo(c.x() - 1.8, c.y() - 4.0);
            back.lineTo(c.x() + 4.0, c.y() - 4.0);
            back.lineTo(c.x() + 4.0, c.y() + 1.8);
            back.lineTo(c.x() + 2.0, c.y() + 1.8);
            painter.drawPath(back);
        }
        break;
    case WindowButtonKind::Close:
        painter.setPen(QPen(glyph, 1.5, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(c.x() - 3.4, c.y() - 3.4), QPointF(c.x() + 3.4, c.y() + 3.4));
        painter.drawLine(QPointF(c.x() + 3.4, c.y() - 3.4), QPointF(c.x() - 3.4, c.y() + 3.4));
        break;
    }
}

WindowChrome::WindowChrome(QMainWindow& window, QWidget& headerBar, QHBoxLayout& leftSlot, QHBoxLayout& rightSlot,
                           const ButtonLayout& layout)
    : QObject(&window), window_(window), headerBar_(headerBar)
{
    window_.setWindowFlags(window_.windowFlags() | Qt::Window | Qt::FramelessWindowHint
                           | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);
    window_.setAttribute(Qt::WA_TranslucentBackground, true);
    window_.setAttribute(Qt::WA_Hover, true);
    window_.setProperty("frameless", true);
    if (auto* bar = window_.statusBar())
        bar->setSizeGripEnabled(false);

    const auto makeButton = [this](WindowButtonKind kind) {
        auto* btn = new WindowButton(kind, &headerBar_);
        buttons_.append(btn);
        switch (kind) {
        case WindowButtonKind::Minimize:
            connect(btn, &QAbstractButton::clicked, &window_, [this] { window_.showMinimized(); });
            break;
        case WindowButtonKind::Maximize:
            maximizeButtons_.append(btn);
            connect(btn, &QAbstractButton::clicked, &window_, [this] { toggleMaximize(); });
            break;
        case WindowButtonKind::Close:
            connect(btn, &QAbstractButton::clicked, &window_, [this] { window_.close(); });
            break;
        }
        return btn;
    };

    if (!layout.left.isEmpty()) {
        for (const auto kind : layout.left)
            leftSlot.addWidget(makeButton(kind), 0, Qt::AlignVCenter);
        leftSlot.addSpacing(6);
    }

    if (!layout.right.isEmpty()) {
        auto* divider = new QFrame(&headerBar_);
        divider->setObjectName(QStringLiteral("headerDivider"));
        divider->setFixedSize(1, 18);
        rightSlot.addSpacing(6);
        rightSlot.addWidget(divider, 0, Qt::AlignVCenter);
        rightSlot.addSpacing(6);
        for (const auto kind : layout.right)
            rightSlot.addWidget(makeButton(kind), 0, Qt::AlignVCenter);
    }

    borderOverlay_ = new FrameBorder(window_, *this);
    borderOverlay_->setGeometry(window_.rect());
    borderOverlay_->raise();

    if (auto* app = QCoreApplication::instance())
        app->installEventFilter(this);

    syncState();
}

WindowChrome::~WindowChrome()
{
    if (auto* app = QCoreApplication::instance())
        app->removeEventFilter(this);
}

bool WindowChrome::rounded() const
{
    return rounded_;
}

int WindowChrome::cornerRadius() const
{
    return rounded_ ? windowCornerRadius : 0;
}

void WindowChrome::paintBackdrop(QPainter& painter) const
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#19191E"));
    if (rounded_) {
        const auto box = QRectF(window_.rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.drawRoundedRect(box, windowCornerRadius, windowCornerRadius);
    } else {
        painter.drawRect(window_.rect());
    }
    painter.restore();
}

bool WindowChrome::isSquareState() const
{
    if (window_.windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen))
        return true;
    if (const auto* screen = window_.screen()) {
        const QRect avail = screen->availableGeometry();
        if (avail.isValid() && avail.width() >= 1200 &&
            window_.height() >= avail.height() - 48 && window_.height() <= avail.height() + 4 &&
            std::abs(window_.width() - avail.width() / 2) <= 4) {
            return true;
        }
    }
    return false;
}

void WindowChrome::syncState()
{
    const bool nextRounded = !isSquareState();
    const bool changed = nextRounded != rounded_;
    rounded_ = nextRounded;

    const QMargins targetMargins = rounded_ ? QMargins(1, 1, 1, 1) : QMargins(0, 0, 0, 0);
    if (window_.contentsMargins() != targetMargins)
        window_.setContentsMargins(targetMargins);

    if (headerBar_.property("rounded").toBool() != rounded_ || changed) {
        headerBar_.setProperty("rounded", rounded_);
        repolish(&headerBar_);
    }
    if (auto* bar = window_.statusBar()) {
        if (bar->property("rounded").toBool() != rounded_ || changed) {
            bar->setProperty("rounded", rounded_);
            repolish(bar);
        }
    }
    const bool maximized = window_.isMaximized();
    for (auto* button : maximizeButtons_)
        button->setMaximized(maximized);

    if (borderOverlay_) {
        borderOverlay_->setVisible(rounded_);
        borderOverlay_->setGeometry(window_.rect());
        borderOverlay_->raise();
        borderOverlay_->update();
    }
    if (changed)
        window_.update();
}

bool WindowChrome::inHeaderDragArea(QWidget* target) const
{
    if (!target)
        return false;
    if (target != &headerBar_ && !headerBar_.isAncestorOf(target))
        return false;
    for (QWidget* node = target; node && node != &headerBar_; node = node->parentWidget()) {
        if (qobject_cast<QAbstractButton*>(node))
            return false;
    }
    return true;
}

void WindowChrome::updateCursor(const QPoint& pos)
{
    const Qt::Edges edges = (window_.isMaximized() || window_.isFullScreen())
                                ? Qt::Edges{}
                                : hitTestResizeEdges(window_.rect(), pos);
    if (edges != Qt::Edges{}) {
        const auto shape = cursorForEdges(edges);
        if (!cursorOverridden_ || activeCursor_ != shape) {
            window_.setCursor(shape);
            activeCursor_ = shape;
            cursorOverridden_ = true;
        }
    } else if (cursorOverridden_) {
        window_.unsetCursor();
        activeCursor_ = Qt::ArrowCursor;
        cursorOverridden_ = false;
    }
}

void WindowChrome::toggleMaximize()
{
    if (window_.isMaximized())
        window_.showNormal();
    else
        window_.showMaximized();
}

void WindowChrome::showWindowMenu(const QPoint& globalPos)
{
    QMenu menu(&window_);
    auto* minimizeAction = menu.addAction(QStringLiteral("Minimize"));
    auto* maximizeAction = menu.addAction(window_.isMaximized() ? QStringLiteral("Restore") : QStringLiteral("Maximize"));
    menu.addSeparator();
    auto* closeAction = menu.addAction(QStringLiteral("Close"));
    connect(minimizeAction, &QAction::triggered, &window_, [this] { window_.showMinimized(); });
    connect(maximizeAction, &QAction::triggered, &window_, [this] { toggleMaximize(); });
    connect(closeAction, &QAction::triggered, &window_, [this] { window_.close(); });
    menu.exec(globalPos);
}

bool WindowChrome::eventFilter(QObject* watched, QEvent* event)
{
    if (!watched || !watched->isWidgetType())
        return false;

    if (watched == &window_) {
        switch (event->type()) {
        case QEvent::WindowStateChange:
        case QEvent::Resize:
        case QEvent::Move:
        case QEvent::Show:
            syncState();
            break;
        case QEvent::ActivationChange:
            if (borderOverlay_)
                borderOverlay_->update();
            for (auto* button : buttons_)
                button->update();
            break;
        case QEvent::HoverMove:
            updateCursor(static_cast<QHoverEvent*>(event)->position().toPoint());
            break;
        case QEvent::HoverLeave:
        case QEvent::Leave:
            if (cursorOverridden_) {
                window_.unsetCursor();
                cursorOverridden_ = false;
                activeCursor_ = Qt::ArrowCursor;
            }
            break;
        default:
            break;
        }
    }

    auto* target = static_cast<QWidget*>(watched);
    if (target->window() != &window_)
        return false;

    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const QPoint pos = window_.mapFromGlobal(mouse->globalPosition().toPoint());
        if (mouse->button() == Qt::LeftButton) {
            if (!window_.isMaximized() && !window_.isFullScreen()) {
                const auto edges = hitTestResizeEdges(window_.rect(), pos);
                if (edges != Qt::Edges{}) {
                    dragCandidate_ = false;
                    if (auto* handle = window_.windowHandle())
                        handle->startSystemResize(edges);
                    return true;
                }
            }
            if (inHeaderDragArea(target)) {
                dragCandidate_ = true;
                dragOrigin_ = mouse->globalPosition().toPoint();
            }
        } else if (mouse->button() == Qt::RightButton && inHeaderDragArea(target)) {
            dragCandidate_ = false;
            showWindowMenu(mouse->globalPosition().toPoint());
            return true;
        }
        break;
    }
    case QEvent::MouseMove: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (dragCandidate_ && (mouse->buttons() & Qt::LeftButton)) {
            const int moved = (mouse->globalPosition().toPoint() - dragOrigin_).manhattanLength();
            if (moved >= 4) {
                dragCandidate_ = false;
                if (auto* handle = window_.windowHandle())
                    handle->startSystemMove();
                return true;
            }
        } else if (mouse->buttons() == Qt::NoButton) {
            updateCursor(window_.mapFromGlobal(mouse->globalPosition().toPoint()));
        }
        break;
    }
    case QEvent::MouseButtonRelease:
        dragCandidate_ = false;
        break;
    case QEvent::MouseButtonDblClick: {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && inHeaderDragArea(target)) {
            dragCandidate_ = false;
            toggleMaximize();
            return true;
        }
        break;
    }
    default:
        break;
    }

    return false;
}

}
