/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QImage>
#include <QString>

#include <functional>

class QWidget;

// Asks where to save image and saves it there, without blocking: the dialogs
// are children of parent and go away with it, a viewer window included.
// saved gets the path once the image is on disk; failures are reported to the
// user already.
void saveScreenshotInteractively(QWidget *parent, const QImage &image, const QString &baseName, std::function<void(const QString &)> saved);
