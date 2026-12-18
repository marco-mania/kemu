/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "vmstorepaths.h"

#include <QFile>
#include <QFileInfo>

bool VmStorePaths::isManagedVmDir(const QDir &store, const QDir &dir)
{
    const QString base = QDir::cleanPath(store.absolutePath());
    const QString path = QDir::cleanPath(dir.absolutePath());

    if (base.isEmpty() || path == base)
        return false;

    return QFileInfo(path).absolutePath() == base;
}

VmStorePaths::Removal VmStorePaths::removeVmDir(const QDir &store, const QDir &dir)
{
    if (!isManagedVmDir(store, dir))
        return Removal::Refused;

    const QString path = dir.absolutePath();
    if (QFileInfo(path).isSymLink())
        return QFile::remove(path) ? Removal::LinkRemoved : Removal::Incomplete;

    return QDir(path).removeRecursively() ? Removal::Removed : Removal::Incomplete;
}
