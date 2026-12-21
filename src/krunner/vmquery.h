/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArrayView>
#include <QDir>
#include <QList>
#include <QSet>
#include <QString>

// What the KRunner plugin finds: KEMU's VMs by name, and which of them run.
namespace VmQuery
{
// Names of the VMs in @p store: its folders with a config.json, as KEMU
// lists them.
QStringList vmNames(const QDir &store);

// Paths of the listening Unix sockets in @p procNetUnix, the contents of
// /proc/net/unix. A VM runs while its QEMU listens on its monitor socket;
// the socket file a killed QEMU leaves behind is not listed there.
QSet<QString> listeningSockets(QByteArrayView procNetUnix);

enum class Fit {
    Exact,
    Prefix,
    Infix,
    // By the keyword "vm".
    Listed,
};

struct Hit {
    QString name;
    Fit fit;

    bool operator==(const Hit &other) const = default;
};

// The VMs among @p names that @p query finds, best first. Names match from
// three characters on, case-insensitively; after the keyword "vm" all VMs
// whose name contains the rest do.
QList<Hit> find(const QString &query, const QStringList &names);
}
