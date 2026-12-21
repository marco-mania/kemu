/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include "utils/discardoverlays.h"
#include "utils/tpmstate.h"

using namespace Qt::StringLiterals;

namespace
{
bool write(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray sha256(const QString &path)
{
    return QCryptographicHash::hash(read(path), QCryptographicHash::Sha256);
}

// The output of qemu-img or qemu-io; none on failure.
std::optional<QByteArray> run(const QString &program, const QStringList &args)
{
    QProcess process;
    process.start(program, args);
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::nullopt;
    return process.readAllStandardOutput();
}
}

class DiscardOverlaysTest : public QObject
{
    Q_OBJECT

    QString m_qemuImg;
    QString m_qemuIo;
    QTemporaryDir m_tmp;
    QString m_vmDir;
    QList<DiscardOverlays::Image> m_images;
    QString m_vars;

private Q_SLOTS:
    void initTestCase()
    {
        m_qemuImg = QStandardPaths::findExecutable(u"qemu-img"_s);
        m_qemuIo = QStandardPaths::findExecutable(u"qemu-io"_s);
        QVERIFY(m_tmp.isValid());
    }

    // A VM with a system disk, an extra disk, UEFI variables and TPM state,
    // and a floppy image outside its folder.
    void init()
    {
        const QString base = m_tmp.path() + u'/' + QString::fromLatin1(QTest::currentTestFunction());
        m_vmDir = base + u"/Debian 12"_s;
        QVERIFY(QDir().mkpath(m_vmDir));
        m_vars = m_vmDir + u"/OVMF_VARS.fd"_s;
        QVERIFY(write(m_vars, "uefi variables"));
        QVERIFY(write(m_vmDir + u'/' + QLatin1StringView(TpmState::FileName), "tpm state"));
        const QString floppy = base + u"/boot.img"_s;
        QVERIFY(write(floppy, QByteArray(1474560, '\0')));
        m_images = {{m_vmDir + u"/disk.qcow2"_s, u"qcow2"_s}, {m_vmDir + u"/data.qcow2"_s, u"qcow2"_s}, {floppy, u"raw"_s}};
        if (!m_qemuImg.isEmpty()) {
            for (const QString &disk : {u"disk.qcow2"_s, u"data.qcow2"_s})
                QVERIFY(run(m_qemuImg, {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, m_vmDir + u'/' + disk, u"8M"_s}));
        }
    }

    void overlaysAndCopies()
    {
        if (m_qemuImg.isEmpty())
            QSKIP("qemu-img is not installed");

        QString error;
        const auto run = DiscardOverlays::prepare(m_vmDir, m_images, m_vars, true, m_qemuImg, &error);
        QVERIFY2(run, qPrintable(error));
        const QString dir = DiscardOverlays::dirPath(m_vmDir);
        QCOMPARE(dir, m_vmDir + u"/.discard"_s);
        QCOMPARE(run->files.size(), 4);

        for (const DiscardOverlays::Image &image : std::as_const(m_images)) {
            const QString overlay = run->pathFor(image.path);
            QVERIFY(overlay.startsWith(dir + u'/'));
            const QJsonObject info = QJsonDocument::fromJson(::run(m_qemuImg, {u"info"_s, u"--output=json"_s, overlay}).value_or(QByteArray())).object();
            QCOMPARE(info.value(u"format"_s).toString(), u"qcow2"_s);
            QCOMPARE(info.value(u"backing-filename"_s).toString(), image.path);
            QCOMPARE(info.value(u"backing-filename-format"_s).toString(), image.format);
            QCOMPARE(info.value(u"virtual-size"_s).toInteger(), image.format == u"raw"_s ? 1474560 : 8 * 1024 * 1024);
        }

        QCOMPARE(read(run->pathFor(m_vars)), QByteArray("uefi variables"));
        QVERIFY(run->pathFor(m_vars).startsWith(dir + u'/'));
        QCOMPARE(run->tpmDir, dir + u"/tpm"_s);
        QCOMPARE(read(run->tpmDir + u'/' + QLatin1StringView(TpmState::FileName)), QByteArray("tpm state"));

        // Other files keep their path; relative paths find their overlay.
        QCOMPARE(run->pathFor(u"/elsewhere/image.iso"_s), u"/elsewhere/image.iso"_s);
        const QString cwd = QDir::currentPath();
        QDir::setCurrent(m_vmDir);
        const QString relative = run->pathFor(u"disk.qcow2"_s);
        QDir::setCurrent(cwd);
        QCOMPARE(relative, run->pathFor(m_vmDir + u"/disk.qcow2"_s));
    }

    // What the guest writes ends up in the overlay alone.
    void originalsStayUntouched()
    {
        if (m_qemuImg.isEmpty() || m_qemuIo.isEmpty())
            QSKIP("qemu-img or qemu-io is not installed");

        QString error;
        const auto run = DiscardOverlays::prepare(m_vmDir, m_images, m_vars, true, m_qemuImg, &error);
        QVERIFY2(run, qPrintable(error));
        for (const DiscardOverlays::Image &image : std::as_const(m_images)) {
            const QByteArray before = sha256(image.path);
            const QString overlay = run->pathFor(image.path);
            QVERIFY(::run(m_qemuIo, {u"-f"_s, u"qcow2"_s, u"-c"_s, u"write -P 0xab 0 64k"_s, overlay}));
            QVERIFY(::run(m_qemuIo, {u"-f"_s, u"qcow2"_s, u"-c"_s, u"read -P 0xab 0 64k"_s, overlay}).value_or(QByteArray()).contains("read 65536/65536"));
            QCOMPARE(sha256(image.path), before);
        }
    }

    void withoutVarsAndTpm()
    {
        if (m_qemuImg.isEmpty())
            QSKIP("qemu-img is not installed");

        QString error;
        const auto run = DiscardOverlays::prepare(m_vmDir, m_images.mid(0, 1), QString(), false, m_qemuImg, &error);
        QVERIFY2(run, qPrintable(error));
        QCOMPARE(run->files.size(), 1);
        QVERIFY(run->tpmDir.isEmpty());
        QCOMPARE(QDir(DiscardOverlays::dirPath(m_vmDir)).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{u"overlay-0.qcow2"_s});
    }

    // A TPM that has not run yet starts from nothing.
    void tpmWithoutState()
    {
        QVERIFY(QFile::remove(m_vmDir + u'/' + QLatin1StringView(TpmState::FileName)));
        QString error;
        const auto run = DiscardOverlays::prepare(m_vmDir, {}, QString(), true, m_qemuImg, &error);
        QVERIFY2(run, qPrintable(error));
        QVERIFY(QFileInfo(run->tpmDir).isDir());
        QVERIFY(QDir(run->tpmDir).isEmpty());
    }

    // After a crash, the next run starts over.
    void leftoversGo()
    {
        const QString dir = DiscardOverlays::dirPath(m_vmDir);
        QVERIFY(QDir().mkpath(dir + u"/tpm"_s));
        QVERIFY(write(dir + u"/overlay-0.qcow2"_s, "left over"));

        QString error;
        const auto run = DiscardOverlays::prepare(m_vmDir, {}, m_vars, false, m_qemuImg, &error);
        QVERIFY2(run, qPrintable(error));
        QCOMPARE(QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{u"OVMF_VARS.fd"_s});
    }

    // A link in place of .discard/ goes; what it points to stays.
    void linkInPlace()
    {
        const QString target = m_tmp.path() + u"/target"_s;
        QVERIFY(QDir().mkpath(target));
        QVERIFY(write(target + u"/keep"_s, "keep"));
        QVERIFY(QFile::link(target, DiscardOverlays::dirPath(m_vmDir)));

        QVERIFY(DiscardOverlays::remove(m_vmDir));
        QVERIFY(!QFileInfo(DiscardOverlays::dirPath(m_vmDir)).isSymLink());
        QCOMPARE(read(target + u"/keep"_s), QByteArray("keep"));

        QVERIFY(QFile::link(target, DiscardOverlays::dirPath(m_vmDir)));
        QString error;
        const auto run = DiscardOverlays::prepare(m_vmDir, {}, m_vars, false, m_qemuImg, &error);
        QVERIFY2(run, qPrintable(error));
        QVERIFY(!QFileInfo(DiscardOverlays::dirPath(m_vmDir)).isSymLink());
        QCOMPARE(QDir(target).entryList(QDir::Files), QStringList{u"keep"_s});
    }

    void failures_data()
    {
        QTest::addColumn<QString>("what");
        QTest::addColumn<bool>("needsQemuImg");

        QTest::newRow("missing image") << u"image"_s << true;
        QTest::newRow("no qemu-img") << u"qemu-img"_s << false;
        QTest::newRow("missing UEFI variables") << u"vars"_s << true;
    }

    // Nothing of a failed run is left.
    void failures()
    {
        QFETCH(QString, what);
        QFETCH(bool, needsQemuImg);
        if (needsQemuImg && m_qemuImg.isEmpty())
            QSKIP("qemu-img is not installed");

        QList<DiscardOverlays::Image> images = m_images;
        QString vars = m_vars;
        QString qemuImg = m_qemuImg;
        QString culprit;
        if (what == u"image"_s) {
            images.append({m_vmDir + u"/missing.qcow2"_s, u"qcow2"_s});
            culprit = images.last().path;
        } else if (what == u"qemu-img"_s) {
            qemuImg = m_tmp.path() + u"/no-qemu-img"_s;
            culprit = images.first().path;
        } else {
            vars = m_vmDir + u"/missing.fd"_s;
            culprit = u".discard/missing.fd"_s;
        }

        QString error;
        QVERIFY(!DiscardOverlays::prepare(m_vmDir, images, vars, true, qemuImg, &error));
        QVERIFY2(error.contains(culprit), qPrintable(error));
        QVERIFY(!QFileInfo::exists(DiscardOverlays::dirPath(m_vmDir)));
    }

    void removeWithoutRun()
    {
        QVERIFY(DiscardOverlays::remove(m_vmDir));
        QVERIFY(write(DiscardOverlays::dirPath(m_vmDir), "a file"));
        QVERIFY(DiscardOverlays::remove(m_vmDir));
        QVERIFY(!QFileInfo::exists(DiscardOverlays::dirPath(m_vmDir)));
    }

    void virtiofsdReadOnly_data()
    {
        QTest::addColumn<QByteArray>("help");
        QTest::addColumn<bool>("readOnly");
        QTest::newRow("with --readonly") << QByteArray("  --readonly\n      Prevent write accesses from the guest\n") << true;
        QTest::newRow("without") << QByteArray("  --shared-dir <SHARED_DIR>\n  --cache <CACHE>\n") << false;
        QTest::newRow("only -o readonly") << QByteArray("  -o readonly\n") << false;
    }

    // A stand-in that prints @p help, as virtiofsd --help does.
    void virtiofsdReadOnly()
    {
        QFETCH(QByteArray, help);
        QFETCH(bool, readOnly);
        const QString virtiofsd = m_tmp.filePath(u"virtiofsd-"_s + QString::fromLatin1(QTest::currentDataTag()).replace(u' ', u'-'));
        QVERIFY(write(virtiofsd, "#!/bin/sh\n[ \"$1\" = --help ] && printf '" + help + "'\n"));
        QVERIFY(QFile::setPermissions(virtiofsd, QFile::ReadOwner | QFile::ExeOwner));
        QCOMPARE(DiscardOverlays::virtiofsdReadOnly(virtiofsd), readOnly);
    }

    void virtiofsdMissing()
    {
        QVERIFY(!DiscardOverlays::virtiofsdReadOnly(m_tmp.filePath(u"no-virtiofsd"_s)));
    }
};

QTEST_GUILESS_MAIN(DiscardOverlaysTest)

#include "discardoverlaystest.moc"
