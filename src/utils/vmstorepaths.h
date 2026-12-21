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
// whole, and none if the store is the root folder.
bool isManagedVmDir(const QDir &store, const QDir &dir);

// The VM store as read from the configuration, which older versions
// stored as typed: relative to @p home unless absolute, cleaned. Empty if
// nothing is configured.
QString storePathFromConfig(const QString &value, const QString &home);

// Where VMs go unless the configuration names a store.
QString defaultStorePath();

// The VM store in use: the one configured as @p value, else the default.
QString storePath(const QString &value, const QString &home);

// The VM store as typed in the settings: trimmed, a leading ~ for @p home,
// cleaned. Empty if nothing was typed.
QString storePathFromInput(const QString &input, const QString &home);

enum class StorePathProblem {
    None,
    Relative,
    Root,
    NotAFolder,
};

StorePathProblem checkStorePath(const QString &path);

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
