/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Which directories KEMU may remove as a whole: only direct children of
// the VM store.

#include <QTest>

#include "utils/vmstorepaths.h"

using namespace Qt::StringLiterals;

namespace
{
const QString kStore = u"/srv/kemu/vms"_s;
}

class VmStorePathsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void isManagedVmDir_data()
    {
        QTest::addColumn<QString>("store");
        QTest::addColumn<QString>("dir");
        QTest::addColumn<bool>("managed");

        QTest::newRow("direct child") << kStore << u"/srv/kemu/vms/Debian"_s << true;
        QTest::newRow("child with spaces and dots") << kStore << u"/srv/kemu/vms/Win 11 v2.1"_s << true;
        QTest::newRow("child, trailing slash") << kStore << u"/srv/kemu/vms/Debian/"_s << true;
        QTest::newRow("child, double slash") << kStore << u"/srv/kemu/vms//Debian"_s << true;
        QTest::newRow("child, back in") << kStore << u"/srv/kemu/vms/Debian/../Fedora"_s << true;
        QTest::newRow("store, trailing slash") << u"/srv/kemu/vms/"_s << u"/srv/kemu/vms/Debian"_s << true;
        QTest::newRow("store, unclean") << u"/srv/kemu/./old/../vms"_s << u"/srv/kemu/vms/Debian"_s << true;

        QTest::newRow("store itself") << kStore << kStore << false;
        QTest::newRow("store itself, trailing slash") << kStore << u"/srv/kemu/vms/"_s << false;
        QTest::newRow("store itself, dot") << kStore << u"/srv/kemu/vms/."_s << false;
        QTest::newRow("root store itself") << u"/"_s << u"/"_s << false;
        QTest::newRow("child, back out") << kStore << u"/srv/kemu/vms/Debian/.."_s << false;
        QTest::newRow("grandchild") << kStore << u"/srv/kemu/vms/Debian/disks"_s << false;
        QTest::newRow("parent") << kStore << u"/srv/kemu"_s << false;
        QTest::newRow("root") << kStore << u"/"_s << false;
        QTest::newRow("up and out") << kStore << u"/srv/kemu/vms/../Debian"_s << false;
        QTest::newRow("sibling sharing the prefix") << kStore << u"/srv/kemu/vms-old"_s << false;
        QTest::newRow("child of that sibling") << kStore << u"/srv/kemu/vms-old/Debian"_s << false;
        QTest::newRow("elsewhere") << kStore << u"/home/marco"_s << false;
    }

    void isManagedVmDir()
    {
        QFETCH(QString, store);
        QFETCH(QString, dir);
        QFETCH(bool, managed);

        QCOMPARE(VmStorePaths::isManagedVmDir(QDir(store), QDir(dir)), managed);
    }

    // MainWindow::getVmDir() builds the directory from the name alone.
    void fromVmName_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("managed");

        QTest::newRow("name") << u"Debian"_s << true;
        QTest::newRow("empty") << QString() << false;
        QTest::newRow("dot") << u"."_s << false;
        QTest::newRow("dot dot") << u".."_s << false;
        QTest::newRow("nested") << u"Debian/disks"_s << false;
        QTest::newRow("traversal") << u"../vms-old"_s << false;
        QTest::newRow("deep traversal") << u"../../../home/marco"_s << false;
        QTest::newRow("absolute") << u"/etc"_s << false;
    }

    void fromVmName()
    {
        QFETCH(QString, name);
        QFETCH(bool, managed);

        const QDir store(kStore);
        QCOMPARE(VmStorePaths::isManagedVmDir(store, QDir(store.absoluteFilePath(name))), managed);
    }
};

QTEST_GUILESS_MAIN(VmStorePathsTest)

#include "vmstorepathstest.moc"
