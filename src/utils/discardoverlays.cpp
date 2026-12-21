/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "discardoverlays.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

#include "utils/tpmstate.h"

using namespace Qt::StringLiterals;

namespace
{
constexpr int QemuImgTimeoutMs = 30000;
constexpr int HelpTimeoutMs = 5000;

// Fails prepare(): nothing of the run is left.
std::optional<DiscardOverlays::Run> fail(const QString &vmDir, QString *error, const QString &reason)
{
    DiscardOverlays::remove(vmDir);
    if (error)
        *error = reason;
    return std::nullopt;
}
}

QString DiscardOverlays::Run::pathFor(const QString &path) const
{
    return files.value(QFileInfo(path).absoluteFilePath(), path);
}

QString DiscardOverlays::dirPath(const QString &vmDir)
{
    return QDir(vmDir).filePath(u".discard"_s);
}

std::optional<DiscardOverlays::Run>
DiscardOverlays::prepare(const QString &vmDir, const QList<Image> &images, const QString &vars, bool tpm, const QString &qemuImg, QString *error)
{
    // Whatever an earlier run left goes first; mkdir() then fails rather than
    // reuse anything in the way.
    const QString dir = dirPath(vmDir);
    if (!remove(vmDir) || !QDir(vmDir).mkdir(u".discard"_s))
        return fail(vmDir, error, i18n("The folder %1 could not be created.", dir));

    Run run;
    // Synchronous: qemu-img only reads the header of the image it backs onto.
    for (qsizetype i = 0; i < images.size(); ++i) {
        const QString image = QFileInfo(images.at(i).path).absoluteFilePath();
        const QString overlay = dir + u"/overlay-%1.qcow2"_s.arg(i);
        QProcess process;
        process.start(qemuImg, {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, u"-b"_s, image, u"-F"_s, images.at(i).format, overlay});
        const bool done = process.waitForFinished(QemuImgTimeoutMs);
        if (!done || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            const QString detail = done ? QString::fromLocal8Bit(process.readAllStandardError()).trimmed() : process.errorString();
            if (process.state() != QProcess::NotRunning) {
                process.kill();
                process.waitForFinished();
            }
            return fail(vmDir, error, i18n("No overlay could be made for %1: %2", image, detail));
        }
        run.files.insert(image, overlay);
    }

    if (!vars.isEmpty()) {
        const QString original = QFileInfo(vars).absoluteFilePath();
        const QString copy = dir + u'/' + QFileInfo(original).fileName();
        if (!QFile::copy(original, copy))
            return fail(vmDir, error, i18n("The UEFI variables could not be copied to %1.", copy));
        run.files.insert(original, copy);
    }

    if (tpm) {
        run.tpmDir = dir + u"/tpm"_s;
        const QString state = QDir(vmDir).filePath(QLatin1StringView(TpmState::FileName));
        if (!QDir(dir).mkdir(u"tpm"_s) || (QFile::exists(state) && !QFile::copy(state, QDir(run.tpmDir).filePath(QLatin1StringView(TpmState::FileName)))))
            return fail(vmDir, error, i18n("The TPM state could not be copied to %1.", run.tpmDir));
    }

    return run;
}

bool DiscardOverlays::remove(const QString &vmDir)
{
    const QString dir = dirPath(vmDir);
    const QFileInfo info(dir);
    // A link, dangling or not, goes itself; removeRecursively() would empty
    // its target.
    if (info.isSymLink() || (info.exists() && !info.isDir()))
        return QFile::remove(dir);
    return !info.exists() || QDir(dir).removeRecursively();
}

bool DiscardOverlays::virtiofsdReadOnly(const QString &virtiofsd)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(virtiofsd, {u"--help"_s});
    if (!process.waitForFinished(HelpTimeoutMs)) {
        process.kill();
        process.waitForFinished();
        return false;
    }
    return process.readAll().contains("--readonly");
}
