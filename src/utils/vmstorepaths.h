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
}
