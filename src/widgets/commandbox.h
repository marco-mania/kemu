/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QFrame>

class QToolButton;

/**
 * @brief A shell command set off like a terminal, in the colours of the theme.
 *
 * A button to copy the command shows while the mouse or the focus is in the
 * box. It keeps its room while hidden, so nothing moves when it shows.
 */
class CommandBox : public QFrame
{
    Q_OBJECT

public:
    explicit CommandBox(const QString &command, QWidget *parent = nullptr);

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void updateCopy();

    QToolButton *m_copy = nullptr;
    bool m_hovered = false;
};
