/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QStringList>

#include <QHash>

#include <KJob>
#include <KLocalizedString>
#include <KProcess>

#include "utils/externaltools.h"

using namespace Qt::StringLiterals;

class QemuImgProcess;

class CloneJob : public KJob
{
    Q_OBJECT

public:
    explicit CloneJob(const QString &vmName, const QString &srcPath, const QString &dstPath, const QStringList &diskFileNames, QObject *parent = nullptr);
    ~CloneJob() override;

    // Password of the encrypted disk @p fileName. Its copy is encrypted with
    // the same password, under a LUKS header of its own.
    void setDiskKey(const QString &fileName, const QByteArray &key);

    // Overlays on top of the source disks instead of full copies.
    void setLinked(bool linked)
    {
        m_linked = linked;
    }
    [[nodiscard]] bool isLinked() const
    {
        return m_linked;
    }

    void start() override;

    [[nodiscard]] QString vmName() const
    {
        return m_vmName;
    }
    [[nodiscard]] QString cloneName() const
    {
        return m_cloneName;
    }

protected:
    bool doKill() override;

private:
    bool copyMetadataFiles();
    void startNextDisk();
    void onConvertFinished(bool ok);
    void removeCreatedDir();

    QString m_vmName;
    QString m_cloneName;
    QString m_srcPath;
    QString m_dstPath;

    QStringList m_diskFileNames;
    qsizetype m_index = 0;

    QemuImgProcess *m_process = nullptr;
    QHash<QString, QByteArray> m_diskKeys; // key: file name
    bool m_linked = false;
    bool m_killed = false;
    bool m_createdDstDir = false;
};
