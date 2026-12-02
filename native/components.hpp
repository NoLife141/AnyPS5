#pragma once

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace launcher {

void nativeCaption(QWidget& window);

inline QLabel* text(const QString& content = {}, const QString& role = {}, bool wrap = false)
{
    auto* label = new QLabel(content);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(role);
    label->setWordWrap(wrap);
    return label;
}

inline QPushButton* button(const QString& title, const QString& role = {})
{
    auto* control = new QPushButton(title);
    control->setObjectName(role);
    return control;
}

struct Panel
{
    QFrame* widget;
    QVBoxLayout* body;
    QHBoxLayout* header;
};

inline Panel panel(const QString& title = {})
{
    auto* widget = new QFrame;
    widget->setObjectName("card");
    auto* body = new QVBoxLayout(widget);
    body->setContentsMargins(18, 12, 18, 12);
    body->setSpacing(12);
    auto* header = new QHBoxLayout;
    header->setSpacing(12);
    if (!title.isEmpty())
        header->addWidget(text(title, "panelTitle"), 1);
    body->addLayout(header);
    return {widget, body, header};
}

} // namespace launcher
