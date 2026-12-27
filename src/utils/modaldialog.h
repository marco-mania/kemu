/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QApplication>
#include <QWidget>

/**
 * @brief For closing a window that is deleted with it: whether a modal
 * dialog is open. The code that opened it is still running then and returns
 * into the window, so it has to stay. @p retry is called on @p context once
 * the dialog is gone and that code is done.
 */
template<typename T>
bool postponedByDialog(T *context, void (T::*retry)())
{
    QWidget *dialog = QApplication::activeModalWidget();
    if (!dialog)
        return false;

    QObject::connect(dialog, &QObject::destroyed, context, retry, Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
    dialog->activateWindow();
    return true;
}
