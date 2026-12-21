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
#include <QUuid>

// What the KRunner plugin finds: KEMU's VMs by name, and which of them run.
namespace VmQuery
{
// Names of the VMs in @p store: its folders with a config.json, as KEMU
// lists them.
QStringList vmNames(const QDir &store);

// The UUID in the VM configuration at @p configPath, null if it has none.
QUuid vmUuid(const QString &configPath);

// The UUID that a command line, NUL-separated as /proc/<pid>/cmdline holds
// it, passes with -uuid; null if none.
QUuid uuidArgument(QByteArrayView cmdline);

// The UUIDs that processes of user @p uid below @p proc (/proc) pass with
// -uuid. KEMU passes every VM's UUID to its QEMU, so these are the running
// VMs; a VM without a UUID never shows up as running.
QSet<QUuid> runningUuids(const QDir &proc, uint uid);

// The text KRunner shows for VM @p name. It marks a running VM, since
// KRunner shows a match's subtext only while the match is selected.
QString matchText(const QString &name, bool running);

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
