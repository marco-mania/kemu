/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Which directories KEMU may remove as a whole: only direct children of
// the VM store, and nothing a link in their place points to.

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#include <unistd.h>

#include "utils/vmstorepaths.h"

using namespace Qt::StringLiterals;
using VmStorePaths::Removal;
using VmStorePaths::StorePathProblem;

namespace
{
const QString kStore = u"/srv/kemu/vms"_s;
const QString kHome = u"/home/marco"_s;

bool writeFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
}

// A folder with a file and a subfolder with a file.
bool makeTree(const QString &path)
{
    return QDir().mkpath(path + u"/sub"_s) && writeFile(path + u"/disk.qcow2"_s) && writeFile(path + u"/sub/file"_s);
}

bool treeIntact(const QString &path)
{
    return QFileInfo::exists(path + u"/disk.qcow2"_s) && QFileInfo::exists(path + u"/sub/file"_s);
}
}

class VmStorePathsTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_tmp;
    QString m_store;
    QString m_outside;

    Removal remove(const QString &dir) const
    {
        return VmStorePaths::removeVmDir(QDir(m_store), QDir(dir));
    }

private Q_SLOTS:
    void init()
    {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        m_store = m_tmp->filePath(u"vms"_s);
        m_outside = m_tmp->filePath(u"elsewhere"_s);
        QVERIFY(QDir().mkpath(m_store));
        QVERIFY(makeTree(m_outside));
    }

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
        QTest::newRow("child of a root store") << u"/"_s << u"/home"_s << false;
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

    void storePathFromConfig_data()
    {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QString>("expected");

        QTest::newRow("absolute") << u"/data/vms"_s << u"/data/vms"_s;
        QTest::newRow("unclean") << u"/data//old/../vms/"_s << u"/data/vms"_s;
        QTest::newRow("empty") << QString() << QString();
        QTest::newRow("blank") << u"  "_s << QString();
        // Where an older KEMU started from the menu put the VMs.
        QTest::newRow("relative") << u"vms"_s << u"/home/marco/vms"_s;
        QTest::newRow("tilde") << u"~/vms"_s << u"/home/marco/~/vms"_s;
        QTest::newRow("trailing blank") << u"/data/vms "_s << u"/data/vms "_s;
        QTest::newRow("root") << u"/"_s << u"/"_s;
    }

    void storePathFromConfig()
    {
        QFETCH(QString, value);
        QFETCH(QString, expected);

        QCOMPARE(VmStorePaths::storePathFromConfig(value, kHome), expected);
    }

    // The store in use: the configured one, else the default.
    void storePath_data()
    {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QString>("expected");

        QTest::newRow("configured") << u"/data//vms/"_s << u"/data/vms"_s;
        QTest::newRow("relative") << u"vms"_s << u"/home/marco/vms"_s;
        QTest::newRow("none") << QString() << VmStorePaths::defaultStorePath();
        QTest::newRow("blank") << u"  "_s << VmStorePaths::defaultStorePath();
    }

    void storePath()
    {
        QFETCH(QString, value);
        QFETCH(QString, expected);

        QCOMPARE(VmStorePaths::storePath(value, kHome), expected);
        QVERIFY(VmStorePaths::defaultStorePath().endsWith(u"/kemu/vms"_s));
    }

    void storePathFromInput_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QString>("expected");

        QTest::newRow("absolute") << u"/data/vms"_s << u"/data/vms"_s;
        QTest::newRow("blanks") << u"  /data/vms \t"_s << u"/data/vms"_s;
        QTest::newRow("unclean") << u"/data//old/../vms/"_s << u"/data/vms"_s;
        QTest::newRow("home") << u"~"_s << kHome;
        QTest::newRow("below home") << u"~/VMs"_s << u"/home/marco/VMs"_s;
        QTest::newRow("below home, unclean") << u"~//old/../VMs/"_s << u"/home/marco/VMs"_s;
        QTest::newRow("another user's home") << u"~bob/vms"_s << u"~bob/vms"_s;
        QTest::newRow("relative") << u"vms/"_s << u"vms"_s;
        QTest::newRow("empty") << QString() << QString();
        QTest::newRow("blank") << u"  "_s << QString();
    }

    void storePathFromInput()
    {
        QFETCH(QString, input);
        QFETCH(QString, expected);

        QCOMPARE(VmStorePaths::storePathFromInput(input, kHome), expected);
    }

    void checkStorePath_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<StorePathProblem>("problem");

        QTest::newRow("absolute") << u"/data/vms"_s << StorePathProblem::None;
        QTest::newRow("below home") << u"~/VMs"_s << StorePathProblem::None;
        QTest::newRow("empty, for the default") << QString() << StorePathProblem::None;
        QTest::newRow("relative") << u"vms"_s << StorePathProblem::Relative;
        QTest::newRow("another user's home") << u"~bob/vms"_s << StorePathProblem::Relative;
        QTest::newRow("root") << u"/"_s << StorePathProblem::Root;
        QTest::newRow("root, unclean") << u"//tmp/.."_s << StorePathProblem::Root;
    }

    void checkStorePath()
    {
        QFETCH(QString, input);
        QFETCH(StorePathProblem, problem);

        QCOMPARE(VmStorePaths::checkStorePath(VmStorePaths::storePathFromInput(input, kHome)), problem);
    }

    void checkStorePathOnDisk()
    {
        const QString file = m_tmp->filePath(u"file"_s);
        QVERIFY(writeFile(file));

        QCOMPARE(VmStorePaths::checkStorePath(m_store), StorePathProblem::None);
        QCOMPARE(VmStorePaths::checkStorePath(file), StorePathProblem::NotAFolder);
    }

    void removesAFolder()
    {
        const QString vm = m_store + u"/vm"_s;
        QVERIFY(makeTree(vm));

        QCOMPARE(remove(vm), Removal::Removed);
        QVERIFY(!QFileInfo::exists(vm));
    }

    void nothingThere()
    {
        QCOMPARE(remove(m_store + u"/vm"_s), Removal::Removed);
    }

    void removesALinkButNotItsTarget_data()
    {
        QTest::addColumn<QString>("suffix");

        QTest::newRow("plain") << QString();
        QTest::newRow("trailing slash") << u"/"_s;
    }

    void removesALinkButNotItsTarget()
    {
        QFETCH(QString, suffix);

        const QString vm = m_store + u"/vm"_s;
        QVERIFY(QFile::link(m_outside, vm));

        const Removal removal = remove(vm + suffix);
        QVERIFY(treeIntact(m_outside));
        QCOMPARE(removal, Removal::LinkRemoved);
        QVERIFY(!QFileInfo(vm).isSymLink());
    }

    void removesALinkToAnotherVm()
    {
        const QString a = m_store + u"/a"_s;
        const QString b = m_store + u"/b"_s;
        QVERIFY(makeTree(a));
        QVERIFY(QFile::link(a, b));

        const Removal removal = remove(b);
        QVERIFY(treeIntact(a));
        QCOMPARE(removal, Removal::LinkRemoved);
    }

    void removesADanglingLink()
    {
        const QString vm = m_store + u"/vm"_s;
        QVERIFY(QFile::link(m_tmp->filePath(u"gone"_s), vm));

        QCOMPARE(remove(vm), Removal::LinkRemoved);
        QVERIFY(!QFileInfo(vm).isSymLink());
    }

    void followsNoLinkInside()
    {
        const QString vm = m_store + u"/vm"_s;
        QVERIFY(QDir().mkpath(vm));
        QVERIFY(QFile::link(m_outside, vm + u"/shared"_s));
        QVERIFY(QFile::link(m_outside + u"/disk.qcow2"_s, vm + u"/disk.qcow2"_s));

        const Removal removal = remove(vm);
        QVERIFY(treeIntact(m_outside));
        QCOMPARE(removal, Removal::Removed);
        QVERIFY(!QFileInfo::exists(vm));
    }

    void refusesWhatIsNotAVmFolder()
    {
        const QString vm = m_store + u"/vm"_s;
        QVERIFY(makeTree(vm));

        QCOMPARE(remove(vm + u"/sub"_s), Removal::Refused);
        QCOMPARE(remove(m_store), Removal::Refused);
        QCOMPARE(remove(m_outside), Removal::Refused);
        QVERIFY(treeIntact(vm));
        QVERIFY(treeIntact(m_outside));
    }

    void reportsWhatIsLeft()
    {
        if (::geteuid() == 0)
            QSKIP("root may remove anything");

        const QString vm = m_store + u"/vm"_s;
        QVERIFY(makeTree(vm));
        const QFile::Permissions readOnly = QFile::ReadOwner | QFile::ExeOwner;
        QVERIFY(QFile::setPermissions(vm + u"/sub"_s, readOnly));

        const Removal removal = remove(vm);
        QVERIFY(QFile::setPermissions(vm + u"/sub"_s, readOnly | QFile::WriteOwner));
        QCOMPARE(removal, Removal::Incomplete);
    }
};

QTEST_GUILESS_MAIN(VmStorePathsTest)

#include "vmstorepathstest.moc"
