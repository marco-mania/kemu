/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "commandbox.h"

#include <QApplication>
#include <QClipboard>
#include <QEnterEvent>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QToolButton>

#include <KLocalizedString>

using namespace Qt::StringLiterals;

CommandBox::CommandBox(const QString &command, QWidget *parent)
    : QFrame(parent)
{
    setFrameShape(QFrame::StyledPanel);
    setBackgroundRole(QPalette::AlternateBase);
    setAutoFillBackground(true);

    auto *text = new QLabel(command, this);
    text->setTextFormat(Qt::PlainText);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    // Reachable with Tab, which brings up the button as well.
    text->setFocusPolicy(Qt::StrongFocus);

    m_copy = new QToolButton(this);
    m_copy->setAutoRaise(true);
    m_copy->setIcon(QIcon::fromTheme(u"edit-copy"_s));
    // Shown in place of the icon where the theme lacks it.
    m_copy->setText(i18nc("@action:button", "Copy"));
    m_copy->setToolTip(i18nc("@info:tooltip", "Copy the command"));
    m_copy->setAccessibleName(i18nc("@action:button", "Copy %1", command));
    QSizePolicy keepRoom = m_copy->sizePolicy();
    keepRoom.setRetainSizeWhenHidden(true);
    m_copy->setSizePolicy(keepRoom);
    m_copy->hide();
    connect(m_copy, &QToolButton::clicked, this, [this, command] {
        QGuiApplication::clipboard()->setText(command);
        // Confirms the copy for a moment.
        m_copy->setIcon(QIcon::fromTheme(u"dialog-ok-apply"_s));
        QTimer::singleShot(1500, m_copy, [this] {
            m_copy->setIcon(QIcon::fromTheme(u"edit-copy"_s));
        });
    });

    const int margin = text->fontMetrics().height() / 3;
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(margin, 0, 0, 0);
    layout->setSpacing(margin);
    layout->addWidget(text, 1);
    layout->addWidget(m_copy);

    connect(qApp, &QApplication::focusChanged, this, [this] {
        updateCopy();
    });
}

void CommandBox::enterEvent(QEnterEvent *event)
{
    m_hovered = true;
    updateCopy();
    QFrame::enterEvent(event);
}

void CommandBox::leaveEvent(QEvent *event)
{
    m_hovered = false;
    updateCopy();
    QFrame::leaveEvent(event);
}

void CommandBox::updateCopy()
{
    m_copy->setVisible(m_hovered || isAncestorOf(QApplication::focusWidget()));
}
