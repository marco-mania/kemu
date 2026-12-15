/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDialog>

/**
 * @brief Says how to install kemu-agent from the CD image in the guest.
 *
 * Not modal, so it can stay open while the command is typed in the guest.
 * Each command sits in a box of its own; a small button to copy it shows
 * up while the pointer is over the box or the box has the focus.
 */
class AgentMediumDialog : public QDialog
{
    Q_OBJECT

public:
    // guestVersion is the kemu-agent the guest runs now; empty when unknown.
    AgentMediumDialog(const QString &vmName, const QString &mediumVersion, const QString &guestVersion, QWidget *parent = nullptr);
};
