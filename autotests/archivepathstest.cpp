/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// What the import of KEMU archives and OVA files takes from the archive:
// the VM name and the paths of its entries.

#include <QTemporaryDir>
#include <QTest>

#include "utils/archivepaths.h"
#include "utils/vmconfig.h"

using namespace Qt::StringLiterals;

class ArchivePathsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void sanitizeVmName_data()
    {
        QTest::addColumn<QString>("raw");
        QTest::addColumn<QString>("expected");

        QTest::newRow("plain") << u"Ubuntu 24.04"_s << u"Ubuntu 24.04"_s;
        QTest::newRow("outer spaces") << u"  Debian  "_s << u"Debian"_s;
        QTest::newRow("separators") << u"a/b\\c:d"_s << u"a_b_c_d"_s;
        QTest::newRow("traversal") << u"../../etc"_s << u"_.._etc"_s;
        QTest::newRow("leading dots") << u"...hidden"_s << u"hidden"_s;
        QTest::newRow("dot, then space") << u". x"_s << u"x"_s;
        QTest::newRow("trailing dot") << u"Ubuntu 24.04."_s << u"Ubuntu 24.04"_s;
        QTest::newRow("dots and spaces at both ends") << u". . x . ."_s << u"x"_s;
        QTest::newRow("control characters") << u"a\tb\nc"_s << u"a_b_c"_s;
        QTest::newRow("non-ASCII") << u"Grüße"_s << u"Gr__e"_s;
        // Each half of a surrogate pair becomes one '_'.
        QTest::newRow("outside the BMP") << u"VM\U0001F600"_s << u"VM__"_s;
        QTest::newRow("empty") << QString() << QString();
        QTest::newRow("dots only") << u"..."_s << QString();
        QTest::newRow("spaces only") << u"   "_s << QString();
        QTest::newRow("long") << QString(120, u'a') << QString(64, u'a');
        QTest::newRow("long, cut before a dot") << QString(63, u'a') + u". b"_s << QString(63, u'a');
    }

    void sanitizeVmName()
    {
        QFETCH(QString, raw);
        QFETCH(QString, expected);
        const QString name = ArchivePaths::sanitizeVmName(raw);
        QCOMPARE(name, expected);
        // A name the VM settings take as it is, or none.
        QString error;
        QVERIFY2(name.isEmpty() || VMConfig::isValidVmName(name, &error), qPrintable(error));
    }

    void isSafeEntryName_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("safe");

        QTest::newRow("file") << u"disk.qcow2"_s << true;
        QTest::newRow("nested") << u"disks/one/disk1.vmdk"_s << true;
        QTest::newRow("double slash") << u"a//b"_s << true;
        QTest::newRow("trailing slash") << u"dir/"_s << true;
        QTest::newRow("dots in a name") << u"..hidden"_s << true;
        QTest::newRow("dots after a slash") << u"a/..b"_s << true;
        QTest::newRow("255 characters") << QString(255, u'a') << true;

        QTest::newRow("empty") << QString() << false;
        QTest::newRow("slashes only") << u"//"_s << false;
        QTest::newRow("absolute") << u"/etc/passwd"_s << false;
        QTest::newRow("parent") << u"../x"_s << false;
        QTest::newRow("parent inside") << u"a/../b"_s << false;
        QTest::newRow("parent at the end") << u"a/.."_s << false;
        QTest::newRow("current") << u"."_s << false;
        QTest::newRow("current first") << u"./x"_s << false;
        QTest::newRow("current inside") << u"a/./b"_s << false;
        QTest::newRow("backslash") << u"a\\b"_s << false;
        QTest::newRow("backslash parent") << u"..\\x"_s << false;
        // Qt reads it as a resource path, which is absolute.
        QTest::newRow("resource") << u":/x"_s << false;
        QTest::newRow("256 characters") << QString(256, u'a') << false;
    }

    void isSafeEntryName()
    {
        QFETCH(QString, name);
        QFETCH(bool, safe);
        QCOMPARE(ArchivePaths::isSafeEntryName(name), safe);
    }

    void resolveWithin_data()
    {
        QTest::addColumn<QString>("relative");
        QTest::addColumn<QString>("expected"); // below the base; empty if refused

        QTest::newRow("file") << u"disk.qcow2"_s << u"disk.qcow2"_s;
        QTest::newRow("nested") << u"disks/one/disk1.vmdk"_s << u"disks/one/disk1.vmdk"_s;
        QTest::newRow("double slash") << u"a//b"_s << u"a/b"_s;
        QTest::newRow("trailing slash") << u"dir/"_s << u"dir"_s;
        QTest::newRow("VM name") << u"My VM"_s << u"My VM"_s;
        QTest::newRow("non-ASCII") << u"Grüße/ü.txt"_s << u"Grüße/ü.txt"_s;
        QTest::newRow("parent") << u"../x"_s << QString();
        QTest::newRow("absolute") << u"/etc/passwd"_s << QString();
        QTest::newRow("empty") << QString() << QString();
    }

    void resolveWithin()
    {
        QFETCH(QString, relative);
        QFETCH(QString, expected);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString resolved = ArchivePaths::resolveWithin(QDir(dir.path()), relative);
        QCOMPARE(resolved, expected.isEmpty() ? QString() : dir.path() + u'/' + expected);
    }

    // The base as callers may spell it.
    void resolveWithinAnUncleanBase()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(u"vms"_s));
        const QString base = dir.path() + u"/vms/../vms/"_s;
        QCOMPARE(ArchivePaths::resolveWithin(QDir(base), u"My VM"_s), dir.path() + u"/vms/My VM"_s);
        // Nothing reaches a sibling whose name starts like the base.
        QCOMPARE(ArchivePaths::resolveWithin(QDir(base), u"../vms-other/x"_s), QString());
    }
};

QTEST_GUILESS_MAIN(ArchivePathsTest)
#include "archivepathstest.moc"
