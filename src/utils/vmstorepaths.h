/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDir>

namespace VmStorePaths
{
// Whether @p dir is a direct child of the VM store @p store, compared by
// path. Defence in depth: only such a directory may ever be removed as a
// whole.
bool isManagedVmDir(const QDir &store, const QDir &dir);

enum class Removal {
    Removed,
    // A link in place of the folder: the link is gone, what it points to
    // is kept.
    LinkRemoved,
    Incomplete,
    // Not a folder of the VM store.
    Refused,
};

// Removes the VM folder @p dir and never anything outside @p store, so a
// link in its place is not followed, whatever Qt version.
Removal removeVmDir(const QDir &store, const QDir &dir);
}
