/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QByteArrayList>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "vmquery.h"

#include <unistd.h>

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

// NUL-separated, as /proc/<pid>/cmdline holds it.
QByteArray cmdline(const QByteArrayList &args)
{
    return args.join('\0') + '\0';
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

    void vmUuid()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&dir](const QString &name, const QByteArray &bytes) {
            QFile file(dir.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        QVERIFY(write(u"uuid.json"_s, R"({"name": "Debian", "uuid": "0e4a1c2b-5f3d-4e6a-9b8c-7d6e5f4a3b2c"})"));
        QVERIFY(write(u"none.json"_s, R"({"name": "Debian"})"));
        QVERIFY(write(u"invalid.json"_s, R"({"uuid": "Debian"})"));
        QVERIFY(write(u"broken.json"_s, "{"));

        QCOMPARE(VmQuery::vmUuid(dir.filePath(u"uuid.json"_s)), QUuid::fromString(u"0e4a1c2b-5f3d-4e6a-9b8c-7d6e5f4a3b2c"_s));
        QVERIFY(VmQuery::vmUuid(dir.filePath(u"none.json"_s)).isNull());
        QVERIFY(VmQuery::vmUuid(dir.filePath(u"invalid.json"_s)).isNull());
        QVERIFY(VmQuery::vmUuid(dir.filePath(u"broken.json"_s)).isNull());
        QVERIFY(VmQuery::vmUuid(dir.filePath(u"missing.json"_s)).isNull());
    }

    void uuidArgument_data()
    {
        QTest::addColumn<QByteArray>("cmdline");
        QTest::addColumn<QString>("expected");

        const QString uuid = u"0e4a1c2b-5f3d-4e6a-9b8c-7d6e5f4a3b2c"_s;
        const QByteArray arg = uuid.toLatin1();
        QTest::newRow("QEMU") << cmdline({"qemu-system-x86_64", "-name", "guest=Debian", "-uuid", arg, "-m", "4096"}) << uuid;
        QTest::newRow("double dash") << cmdline({"qemu-system-x86_64", "--uuid", arg}) << uuid;
        QTest::newRow("last, without NUL") << cmdline({"qemu-system-x86_64", "-uuid", arg}).chopped(1) << uuid;
        QTest::newRow("no -uuid") << cmdline({"qemu-system-x86_64", "-name", "guest=Debian"}) << QString();
        QTest::newRow("-uuid without value") << cmdline({"qemu-system-x86_64", "-uuid"}) << QString();
        QTest::newRow("not a UUID") << cmdline({"tool", "-uuid", "Debian"}) << QString();
        QTest::newRow("in another argument") << cmdline({"tool", "x-uuid", arg}) << QString();
        QTest::newRow("empty") << QByteArray() << QString();
    }

    void uuidArgument()
    {
        QFETCH(QByteArray, cmdline);
        QFETCH(QString, expected);

        QCOMPARE(VmQuery::uuidArgument(cmdline), expected.isEmpty() ? QUuid() : QUuid::fromString(expected));
    }

    // A fake /proc: process folders with a cmdline each.
    void runningUuids()
    {
        QTemporaryDir proc;
        QVERIFY(proc.isValid());
        const QDir dir(proc.path());
        const auto process = [&dir](const QString &pid, const QByteArray &cmdline) {
            QFile file(dir.filePath(pid) + u"/cmdline"_s);
            return dir.mkdir(pid) && file.open(QIODevice::WriteOnly) && file.write(cmdline) == cmdline.size();
        };
        const QUuid debian = QUuid::createUuid();
        const QUuid fedora = QUuid::createUuid();
        const QUuid self = QUuid::createUuid();
        const auto qemu = [](const QUuid &uuid) {
            return cmdline({"qemu-system-x86_64", "-uuid", uuid.toString(QUuid::WithoutBraces).toLatin1()});
        };
        QVERIFY(process(u"1234"_s, qemu(debian)));
        QVERIFY(process(u"5678"_s, qemu(fedora)));
        QVERIFY(process(u"42"_s, cmdline({"bash"})));
        QVERIFY(process(u"self"_s, qemu(self)));
        QVERIFY(dir.mkdir(u"999"_s));

        QCOMPARE(VmQuery::runningUuids(dir, ::getuid()), (QSet<QUuid>{debian, fedora}));
        QCOMPARE(VmQuery::runningUuids(dir, ::getuid() + 1), QSet<QUuid>());
    }

    // Checked whatever the language, as a translation may change the mark.
    void matchText()
    {
        const QString name = u"Debian 12"_s;
        QCOMPARE(VmQuery::matchText(name, false), name);
        const QString running = VmQuery::matchText(name, true);
        QVERIFY(running.startsWith(name));
        QVERIFY(running.size() > name.size());
    }
};

QTEST_GUILESS_MAIN(VmQueryTest)

#include "vmquerytest.moc"
