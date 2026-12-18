/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// A clone gets a folder of its own, and a failed or cancelled clone removes
// only that folder.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#include "jobs/clonejob.h"
#include "utils/externaltools.h"

using namespace Qt::StringLiterals;

namespace
{
bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
}

class CloneJobTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_tmp;
    QString m_store;
    QString m_src;
    bool m_haveQemuImg = false;

    QString dst() const
    {
        return m_store + u"/clone"_s;
    }

    std::unique_ptr<CloneJob> makeJob(const QStringList &disks = {u"disk.qcow2"_s}) const
    {
        auto job = std::make_unique<CloneJob>(u"src"_s, m_src, dst(), disks);
        job->setAutoDelete(false);
        return job;
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        ExternalTools::instance().refresh();
        m_haveQemuImg = ExternalTools::instance().isAvailable(ExternalTools::QemuImg);
    }

    void init()
    {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        m_store = m_tmp->filePath(u"vms"_s);
        m_src = m_store + u"/src"_s;
        QVERIFY(QDir().mkpath(m_src));
        QVERIFY(writeFile(m_src + u"/config.json"_s, "{}"));
        QVERIFY(writeFile(m_src + u"/notes.txt"_s, "source"));

        if (m_haveQemuImg) {
            QProcess qemuImg;
            qemuImg.start(ExternalTools::instance().path(ExternalTools::QemuImg),
                          {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, m_src + u"/disk.qcow2"_s, u"1M"_s});
            QVERIFY(qemuImg.waitForFinished());
            QCOMPARE(qemuImg.exitCode(), 0);
        }
    }

    void refusesAFolderThatIsThere()
    {
        QVERIFY(QDir().mkpath(dst()));
        // The same name as a file of the source: its copy would fail.
        QVERIFY(writeFile(dst() + u"/config.json"_s, "mine"));
        QVERIFY(writeFile(dst() + u"/keep.txt"_s, "mine"));

        const auto job = makeJob();
        QVERIFY(!job->exec());

        QCOMPARE(readFile(dst() + u"/config.json"_s), "mine");
        QCOMPARE(readFile(dst() + u"/keep.txt"_s), "mine");
        QVERIFY(job->errorText().contains(dst()));
    }

    void refusesAFileThatIsThere()
    {
        QVERIFY(writeFile(dst(), "mine"));

        const auto job = makeJob();
        QVERIFY(!job->exec());

        QCOMPARE(readFile(dst()), "mine");
    }

    void refusesALinkThatIsThere()
    {
        if (!m_haveQemuImg)
            QSKIP("qemu-img is not available");

        // Dangling: the folder it points to would only be made by the clone.
        const QString target = m_tmp->filePath(u"elsewhere"_s);
        QVERIFY(QFile::link(target, dst()));

        const auto job = makeJob();
        QVERIFY(!job->exec());

        QVERIFY(QFileInfo(dst()).isSymLink());
        QVERIFY(!QFileInfo::exists(target));
    }

    void failureRemovesTheNewFolder()
    {
        if (!m_haveQemuImg)
            QSKIP("qemu-img is not available");

        const auto job = makeJob({u"missing.qcow2"_s});
        QVERIFY(!job->exec());

        QVERIFY(!QFileInfo::exists(dst()));
        QCOMPARE(QDir(m_store).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{u"src"_s});
        QCOMPARE(readFile(m_src + u"/notes.txt"_s), "source");
    }

    void cancelRemovesTheNewFolder()
    {
        if (!m_haveQemuImg)
            QSKIP("qemu-img is not available");

        const auto job = makeJob();
        job->start();
        QVERIFY(QFileInfo(dst()).isDir());
        QVERIFY(job->kill());

        QVERIFY(!QFileInfo::exists(dst()));
        QVERIFY(QFileInfo::exists(m_src + u"/disk.qcow2"_s));
    }

    void clonesIntoANewFolder()
    {
        if (!m_haveQemuImg)
            QSKIP("qemu-img is not available");

        const auto job = makeJob();
        QVERIFY2(job->exec(), qPrintable(job->errorText()));

        QCOMPARE(readFile(dst() + u"/notes.txt"_s), "source");
        QVERIFY(QFileInfo::exists(dst() + u"/config.json"_s));
        QVERIFY(QFileInfo::exists(dst() + u"/disk.qcow2"_s));
    }
};

QTEST_GUILESS_MAIN(CloneJobTest)

#include "clonejobtest.moc"
