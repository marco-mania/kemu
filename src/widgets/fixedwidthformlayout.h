/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QFormLayout>

/**
 * @brief Form layout for a dialog that follows its rows in height only.
 *
 * With QLayout::SetFixedSize, a dialog takes the size its layout asks for.
 * After lockWidth(), messages and hints that come and go no longer change
 * its width.
 */
class FixedWidthFormLayout : public QFormLayout
{
public:
    using QFormLayout::QFormLayout;

    /// Keeps the width the rows need now.
    void lockWidth()
    {
        m_width = QFormLayout::sizeHint().width();
        invalidate();
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        QSize hint = QFormLayout::sizeHint();
        if (m_width > 0)
            hint.setWidth(m_width);
        return hint;
    }

private:
    int m_width = 0;
};
