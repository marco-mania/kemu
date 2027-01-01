/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QSpinBox>

class QToolButton;

/**
 * @brief Spin box for the memory of a device, held in MiB.
 *
 * Any size can be typed; the arrow buttons, keys and wheel move between
 * powers of two, the sizes adapters usually have.
 */
class PowerOfTwoSpinBox : public QSpinBox
{
    Q_OBJECT

public:
    using QSpinBox::QSpinBox;

    /// The box with a button beside it listing the powers of two within its
    /// range, the typical sizes. @p button receives that button.
    [[nodiscard]] QWidget *withSizeMenu(QToolButton **button);

    void stepBy(int steps) override;
};
