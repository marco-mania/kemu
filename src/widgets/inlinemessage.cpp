/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "inlinemessage.h"

#include <QCoreApplication>
#include <QIcon>
#include <QResizeEvent>
#include <QStyle>

using namespace Qt::StringLiterals;

namespace
{
// The theme's icon, or the style's where the theme lacks it.
QIcon iconFor(KMessageWidget::MessageType type, const QStyle *style)
{
    switch (type) {
    case KMessageWidget::Positive:
        return QIcon::fromTheme(u"dialog-positive"_s, style->standardIcon(QStyle::SP_DialogApplyButton));
    case KMessageWidget::Information:
        return QIcon::fromTheme(u"dialog-information"_s, style->standardIcon(QStyle::SP_MessageBoxInformation));
    case KMessageWidget::Warning:
        return QIcon::fromTheme(u"dialog-warning"_s, style->standardIcon(QStyle::SP_MessageBoxWarning));
    case KMessageWidget::Error:
        return QIcon::fromTheme(u"dialog-error"_s, style->standardIcon(QStyle::SP_MessageBoxCritical));
    }
    return {};
}

// KMessageWidget keeps its height when its width changes, which cuts the text
// or leaves a gap. A layout request makes it measure the text anew.
class ResizableMessage : public KMessageWidget
{
public:
    using KMessageWidget::KMessageWidget;

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        KMessageWidget::resizeEvent(event);
        if (event->size().width() != event->oldSize().width())
            QCoreApplication::postEvent(this, new QEvent(QEvent::LayoutRequest));
    }
};
}

KMessageWidget *InlineMessage::create(KMessageWidget::MessageType type, QWidget *parent)
{
    auto *message = new ResizableMessage(parent);
    setType(message, type);
    message->setCloseButtonVisible(false);
    message->setWordWrap(true);
    message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    message->setMinimumWidth(0);
    message->hide();
    return message;
}

void InlineMessage::setType(KMessageWidget *message, KMessageWidget::MessageType type)
{
    // Some messages change their type with their text; the same icon again
    // would only lay the message out anew.
    if (message->messageType() == type && !message->icon().isNull())
        return;
    message->setMessageType(type);
    message->setIcon(iconFor(type, message->style()));
}
