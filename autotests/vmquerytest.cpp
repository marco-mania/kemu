/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "vmquery.h"

using namespace Qt::StringLiterals;

namespace
{
// "name:fit" per hit, in order.
QStringList describe(const QList<VmQuery::Hit> &hits)
{
    QStringList result;
    for (const VmQuery::Hit &hit : hits) {
        QString fit;
        switch (hit.fit) {
        case VmQuery::Fit::Exact:
            fit = u"exact"_s;
            break;
        case VmQuery::Fit::Prefix:
            fit = u"prefix"_s;
            break;
        case VmQuery::Fit::Infix:
            fit = u"infix"_s;
            break;
        case VmQuery::Fit::Listed:
            fit = u"listed"_s;
            break;
        }
        result << hit.name + u':' + fit;
    }
    return result;
}

bool touch(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly);
}
}

class VmQueryTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void find_data()
    {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QString>("query");
        QTest::addColumn<QStringList>("expected");

        const QStringList names{u"Debian"_s, u"Debian 12"_s, u"Fedora"_s, u"Old debian"_s, u"Windows 11"_s, u"vm-lab"_s};

        QTest::newRow("two characters") << names << u"de"_s << QStringList();
        QTest::newRow("exact, any case") << names << u"debian"_s << QStringList{u"Debian:exact"_s, u"Debian 12:prefix"_s, u"Old debian:infix"_s};
        QTest::newRow("prefix") << names << u"Deb"_s << QStringList{u"Debian:prefix"_s, u"Debian 12:prefix"_s, u"Old debian:infix"_s};
        QTest::newRow("infix") << names << u"ora"_s << QStringList{u"Fedora:infix"_s};
        QTest::newRow("blanks around") << names << u"  fedora "_s << QStringList{u"Fedora:exact"_s};
        QTest::newRow("no VM") << names << u"ubuntu"_s << QStringList();
        QTest::newRow("best first") << QStringList{u"Old debian"_s, u"Debian 12"_s, u"Debian"_s} << u"debian"_s
                                    << QStringList{u"Debian:exact"_s, u"Debian 12:prefix"_s, u"Old debian:infix"_s};

        const QStringList all{u"Debian:listed"_s,
                              u"Debian 12:listed"_s,
                              u"Fedora:listed"_s,
                              u"Old debian:listed"_s,
                              u"Windows 11:listed"_s,
                              u"vm-lab:listed"_s};
        QTest::newRow("keyword") << names << u"vm"_s << all;
        QTest::newRow("keyword, upper case") << names << u"VM "_s << all;
        QTest::newRow("keyword and name") << names << u"vm deb"_s << QStringList{u"Debian:listed"_s, u"Debian 12:listed"_s, u"Old debian:listed"_s};
        QTest::newRow("keyword and one character") << names << u"vm 1"_s << QStringList{u"Debian 12:listed"_s, u"Windows 11:listed"_s};
        QTest::newRow("keyword and tab") << names << u"vm\tfed"_s << QStringList{u"Fedora:listed"_s};
        QTest::newRow("keyword in a name") << names << u"vm-lab"_s << QStringList{u"vm-lab:exact"_s};
        QTest::newRow("keyword starting a name") << names << u"vm-"_s << QStringList{u"vm-lab:prefix"_s};
        QTest::newRow("keyword without blank") << names << u"vmlab"_s << QStringList();
        QTest::newRow("no VMs") << QStringList() << u"vm"_s << QStringList();
    }

    void find()
    {
        QFETCH(QStringList, names);
        QFETCH(QString, query);
        QFETCH(QStringList, expected);

        QCOMPARE(describe(VmQuery::find(query, names)), expected);
    }

    // As KEMU lists them: folders with a config.json, hidden ones left out.
    void vmNames()
    {
        QTemporaryDir store;
        QVERIFY(store.isValid());
        const QDir dir(store.path());
        for (const QString &vm : {u"b-vm"_s, u"a-vm"_s, u"Debian 12"_s, u".hidden"_s}) {
            QVERIFY(dir.mkdir(vm));
            QVERIFY(touch(dir.filePath(vm) + u"/config.json"_s));
        }
        QVERIFY(dir.mkdir(u"no-config"_s));
        QVERIFY(touch(dir.filePath(u"file.json"_s)));

        QCOMPARE(VmQuery::vmNames(dir), (QStringList{u"Debian 12"_s, u"a-vm"_s, u"b-vm"_s}));
        QCOMPARE(VmQuery::vmNames(QDir(dir.filePath(u"missing"_s))), QStringList());
    }

    void listeningSockets_data()
    {
        QTest::addColumn<QByteArray>("procNetUnix");
        QTest::addColumn<QStringList>("expected");

        const QByteArray header = "Num       RefCount Protocol Flags    Type St Inode Path\n";
        QTest::newRow("listening") << header + "0000000070fa575f: 00000002 00000000 00010000 0001 01   906 /tmp/qm.sock\n" << QStringList{u"/tmp/qm.sock"_s};
        QTest::newRow("connected only") << header + "00000000946d41c3: 00000003 00000000 00000000 0001 03   914 /run/user/1000/client.sock\n" << QStringList();
        QTest::newRow("blanks in the path") << header
                + "0000000011111111: 00000002 00000000 00010000 0001 01  1001 /home/marco/VMs/Debian 12/qemu-monitor.sock\n"
                                            << QStringList{u"/home/marco/VMs/Debian 12/qemu-monitor.sock"_s};
        QTest::newRow("abstract") << header + "0000000022222222: 00000002 00000000 00010000 0001 01  1002 @/tmp/.X11-unix/X0\n" << QStringList();
        QTest::newRow("unnamed") << header + "0000000033333333: 00000002 00000000 00010000 0002 01  1003\n" << QStringList();
        QTest::newRow("last line without line feed") << header + "0000000055555555: 00000002 00000000 00010000 0001 01  1005 /run/user/1000/bus"
                                                     << QStringList{u"/run/user/1000/bus"_s};
        QTest::newRow("several") << header + "0000000070fa575f: 00000002 00000000 00010000 0001 01   906 /tmp/qm.sock\n"
                                       "00000000946d41c3: 00000003 00000000 00000000 0001 03   914 /tmp/qm.sock\n"
                                       "0000000055555555: 00000002 00000000 00010000 0001 01  1005 /run/user/1000/bus\n"
                                 << QStringList{u"/run/user/1000/bus"_s, u"/tmp/qm.sock"_s};
        QTest::newRow("header only") << header << QStringList();
        QTest::newRow("empty") << QByteArray() << QStringList();
    }

    void listeningSockets()
    {
        QFETCH(QByteArray, procNetUnix);
        QFETCH(QStringList, expected);

        QStringList paths = VmQuery::listeningSockets(procNetUnix).values();
        paths.sort();
        QCOMPARE(paths, expected);
    }
};

QTEST_GUILESS_MAIN(VmQueryTest)

#include "vmquerytest.moc"
