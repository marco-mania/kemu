/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "poweroftwospinbox.h"

#include <QHBoxLayout>
#include <QMenu>
#include <QToolButton>

#include <KLocalizedString>

#include <bit>

using namespace Qt::StringLiterals;

QWidget *PowerOfTwoSpinBox::withSizeMenu(QToolButton **button)
{
    auto *presetButton = new QToolButton();
    presetButton->setIcon(QIcon::fromTheme(u"arrow-down"_s));
    presetButton->setPopupMode(QToolButton::InstantPopup);
    presetButton->setToolTip(i18n("Typical sizes"));
    auto *menu = new QMenu(presetButton);
    presetButton->setMenu(menu);
    // Built when opened, for the range the field has at that moment.
    connect(menu, &QMenu::aboutToShow, this, [this, menu]() {
        menu->clear();
        for (int mb = qMax(1, minimum()); mb <= maximum(); mb = static_cast<int>(std::bit_floor(static_cast<unsigned>(mb))) * 2) {
            QAction *action = menu->addAction(mb < 1024 ? i18n("%1 MiB", mb) : i18n("%1 GiB", mb / 1024));
            action->setCheckable(true);
            action->setChecked(mb == value());
            connect(action, &QAction::triggered, this, [this, mb]() {
                setValue(mb);
            });
        }
    });

    auto *field = new QWidget();
    auto *layout = new QHBoxLayout(field);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(this, 1);
    layout->addWidget(presetButton);
    *button = presetButton;
    return field;
}

void PowerOfTwoSpinBox::stepBy(int steps)
{
    auto value = static_cast<unsigned>(qMax(1, this->value()));
    for (; steps > 0 && value < static_cast<unsigned>(maximum()); --steps)
        value = std::bit_floor(value) * 2;
    for (; steps < 0; ++steps)
        value = std::has_single_bit(value) ? value / 2 : std::bit_floor(value);
    setValue(qBound(minimum(), static_cast<int>(value), maximum()));
}
