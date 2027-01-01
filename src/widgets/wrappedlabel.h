/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QLabel>
#include <QResizeEvent>

/**
 * @brief Label that wraps its text and keeps the height of all its lines.
 *
 * A QLabel that wraps asks layouts for the height of fewer lines than it needs
 * in a narrow column, and loses the last one once the dialog gets tight.
 */
class WrappedLabel : public QLabel
{
    Q_OBJECT

public:
    explicit WrappedLabel(QWidget *parent = nullptr)
        : QLabel(parent)
    {
        setWordWrap(true);
    }

    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return QLabel::minimumSizeHint().expandedTo({0, heightForWidth(width())});
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        if (event->size().width() != event->oldSize().width())
            updateGeometry();
    }
};
