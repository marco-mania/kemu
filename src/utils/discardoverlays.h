/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QHash>
#include <QList>
#include <QString>

#include <optional>

// A run that discards its changes: QEMU writes to overlays and copies in the
// VM folder's .discard/ instead of the VM's own disk images, UEFI variables
// and TPM state, and the folder goes when the run ends.
namespace DiscardOverlays
{
// A disk image QEMU may write to, with its qemu-img format.
struct Image {
    QString path;
    QString format;
};

// What a run gets in place of the VM's own files.
struct Run {
    // Overlay or copy per file, by the file's absolute path.
    QHash<QString, QString> files;
    // The state folder for swtpm, empty without a TPM.
    QString tpmDir;

    // The file QEMU gets instead of @p path: its overlay or copy, else
    // @p path itself.
    QString pathFor(const QString &path) const;
};

// .discard/ in @p vmDir.
QString dirPath(const QString &vmDir);

// Sets up .discard/ in @p vmDir afresh: an overlay made with @p qemuImg for
// each of @p images, a copy of @p vars unless empty, and with @p tpm a state
// folder holding a copy of the VM's TPM state, if it has one yet. On
// failure, leaves no .discard/ and tells why in @p error.
std::optional<Run> prepare(const QString &vmDir, const QList<Image> &images, const QString &vars, bool tpm, const QString &qemuImg, QString *error);

// Removes .discard/ from @p vmDir, without following a link in its place.
// True if none is left.
bool remove(const QString &vmDir);

// Whether @p virtiofsd can share a folder read-only: older versions lack
// --readonly.
bool virtiofsdReadOnly(const QString &virtiofsd);
}
