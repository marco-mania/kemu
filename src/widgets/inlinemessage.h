/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <KMessageWidget>

/**
 * @brief Inline messages with the icon of their type.
 *
 * KMessageWidget shows only the colour of its type; an icon beside the text
 * says it again, for those who do not tell the colours apart.
 */
namespace InlineMessage
{
// A message that stays as long as its reason, so without a close button, and
// hidden until there is one. It wraps its text instead of widening the dialog.
[[nodiscard]] KMessageWidget *create(KMessageWidget::MessageType type, QWidget *parent = nullptr);
// Sets the type of @p message and the icon that goes with it.
void setType(KMessageWidget *message, KMessageWidget::MessageType type);
}
