/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "vmstorepaths.h"

#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

bool VmStorePaths::isManagedVmDir(const QDir &store, const QDir &dir)
{
    const QString base = QDir::cleanPath(store.absolutePath());
    const QString path = QDir::cleanPath(dir.absolutePath());

    if (QDir(base).isRoot() || path == base)
        return false;

    return QFileInfo(path).absolutePath() == base;
}

QString VmStorePaths::storePathFromConfig(const QString &value, const QString &home)
{
    // Not trimmed: a store typed with a trailing blank was used that way.
    if (value.trimmed().isEmpty())
        return {};
    return QDir::cleanPath(QDir(home).filePath(value));
}

QString VmStorePaths::defaultStorePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/kemu/vms"_s;
}

QString VmStorePaths::storePath(const QString &value, const QString &home)
{
    const QString path = storePathFromConfig(value, home);
    return path.isEmpty() ? defaultStorePath() : path;
}

QString VmStorePaths::storePathFromInput(const QString &input, const QString &home)
{
    const QString path = input.trimmed();
    if (path == u'~' || path.startsWith(u"~/"))
        return QDir::cleanPath(home + path.mid(1));
    return path.isEmpty() ? QString() : QDir::cleanPath(path);
}

VmStorePaths::StorePathProblem VmStorePaths::checkStorePath(const QString &path)
{
    if (path.isEmpty())
        return StorePathProblem::None;
    if (QDir::isRelativePath(path))
        return StorePathProblem::Relative;
    if (QDir(path).isRoot())
        return StorePathProblem::Root;

    const QFileInfo info(path);
    if (info.exists() && !info.isDir())
        return StorePathProblem::NotAFolder;
    return StorePathProblem::None;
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
