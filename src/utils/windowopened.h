/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QEvent>
#include <QWidget>

/**
 * @brief Whether @p event tells @p window that it was opened, after it
 * started minimized or hidden. The window state does not tell: Wayland does
 * not report a window as minimized, so Qt soon takes it for a normal one and
 * sends it another, spontaneous show event.
 */
inline bool isWindowOpened(const QWidget *window, const QEvent *event)
{
    if (event->type() == QEvent::Show)
        return !event->spontaneous() && !window->isMinimized();
    return event->type() == QEvent::ActivationChange && window->isActiveWindow();
}
