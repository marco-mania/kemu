/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// GuestAgentClient against a scripted qemu-guest-agent on the other end of a
// socketpair, the way QEMU connects the two.

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTest>

#include <memory>
#include <sys/socket.h>

#include "utils/guestagentclient.h"

using namespace Qt::StringLiterals;

namespace
{
// Answers guest-sync-delimited, guest-info and the info commands by itself;
// every other request waits in `held` for the test to answer.
class ScriptedGuestAgent : public QObject
{
public:
    explicit ScriptedGuestAgent(int fd)
    {
        m_socket.setSocketDescriptor(fd, QLocalSocket::ConnectedState);
        connect(&m_socket, &QLocalSocket::readyRead, this, &ScriptedGuestAgent::onReadyRead);
    }

    void reply(const QJsonValue &value)
    {
        send(QJsonDocument(QJsonObject{{u"return"_s, value}}).toJson(QJsonDocument::Compact) + '\n');
    }
    void error(const QString &desc)
    {
        const QJsonObject error{{u"class"_s, u"GenericError"_s}, {u"desc"_s, desc}};
        send(QJsonDocument(QJsonObject{{u"error"_s, error}}).toJson(QJsonDocument::Compact) + '\n');
    }
    void close()
    {
        m_socket.close();
    }

    QJsonValue interfaces = QJsonArray{};
    QList<QJsonObject> held;

private:
    void send(const QByteArray &bytes)
    {
        m_socket.write(bytes);
        m_socket.flush();
    }

    void onReadyRead()
    {
        m_buffer += m_socket.readAll();
        m_buffer.replace('\xff', QByteArray());
        for (qsizetype newline; (newline = m_buffer.indexOf('\n')) >= 0;) {
            const QJsonObject request = QJsonDocument::fromJson(m_buffer.left(newline)).object();
            m_buffer.remove(0, newline + 1);
            const QString command = request.value(u"execute"_s).toString();
            if (command == u"guest-sync-delimited"_s) {
                send(QByteArray(1, '\xff'));
                reply(request.value(u"arguments"_s).toObject().value(u"id"_s));
            } else if (command == u"guest-info"_s) {
                reply(QJsonObject{{u"version"_s, u"9.2.0"_s}});
            } else if (command == u"guest-get-host-name"_s) {
                reply(QJsonObject{{u"host-name"_s, u"fedora"_s}});
            } else if (command == u"guest-get-osinfo"_s) {
                reply(QJsonObject{{u"pretty-name"_s, u"Fedora Linux 43"_s}});
            } else if (command == u"guest-network-get-interfaces"_s) {
                reply(interfaces);
            } else {
                held << request;
            }
        }
    }

    QLocalSocket m_socket;
    QByteArray m_buffer;
};

struct Pair {
    std::unique_ptr<GuestAgentClient> client;
    std::unique_ptr<ScriptedGuestAgent> agent;
};

Pair makePair()
{
    int fds[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
        qFatal("socketpair failed");
    Pair pair;
    pair.client = std::make_unique<GuestAgentClient>();
    pair.client->connectToVm(fds[0]);
    pair.agent = std::make_unique<ScriptedGuestAgent>(fds[1]);
    return pair;
}

bool connectAgent(Pair &pair)
{
    pair.client->setPortOpen(true);
    return QTest::qWaitFor([&] {
        return pair.client->isConnected() && !pair.client->guestInfo().hostName.isEmpty();
    });
}

struct Answer {
    bool called = false;
    bool ok = false;
    QJsonValue result;
    QString error;
};

GuestAgentClient::Callback recorder(const std::shared_ptr<Answer> &answer)
{
    return [answer](bool ok, const QJsonValue &result, const QString &error) {
        answer->called = true;
        answer->ok = ok;
        answer->result = result;
        answer->error = error;
    };
}
QJsonObject address(const QString &ip, const QString &type = u"ipv4"_s)
{
    return {{u"ip-address"_s, ip}, {u"ip-address-type"_s, type}};
}

// As many distinct addresses as a guest likes, IPv6 first.
QJsonArray manyAddresses(int count)
{
    QJsonArray addresses;
    for (int i = 0; i < count; ++i) {
        if (i < 100)
            addresses << address(u"2001:db8::%1"_s.arg(i, 0, 16), u"ipv6"_s);
        else
            addresses << address(u"10.%1.%2.%3"_s.arg(i >> 16).arg((i >> 8) & 255).arg(i & 255));
    }
    return {QJsonObject{{u"name"_s, u"eth0"_s}, {u"ip-addresses"_s, addresses}}};
}
} // namespace

class GuestAgentClientTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void connectsAndReadsGuestInfo()
    {
        Pair pair = makePair();
        QSignalSpy status(pair.client.get(), &GuestAgentClient::statusChanged);
        QCOMPARE(pair.client->status(), GuestAgentClient::Status::Waiting);

        QVERIFY(connectAgent(pair));
        QCOMPARE(status.first().first().value<GuestAgentClient::Status>(), GuestAgentClient::Status::Syncing);
        QCOMPARE(pair.client->version(), u"9.2.0"_s);
        QCOMPARE(pair.client->guestInfo().hostName, u"fedora"_s);
        QCOMPARE(pair.client->guestInfo().osName, u"Fedora Linux 43"_s);
    }

    void answersAndErrorsReachTheirCallbacks()
    {
        Pair pair = makePair();
        QVERIFY(connectAgent(pair));

        auto first = std::make_shared<Answer>();
        auto second = std::make_shared<Answer>();
        pair.client->sendCommand(u"guest-fstrim"_s, {}, recorder(first));
        pair.client->sendCommand(u"guest-set-time"_s, {}, recorder(second));
        // One after the other: the second goes out once the first is answered.
        QTRY_COMPARE(pair.agent->held.size(), 1);

        pair.agent->reply(QJsonObject{{u"paths"_s, QJsonArray{}}});
        QTRY_COMPARE(pair.agent->held.size(), 2);
        QVERIFY(first->called && first->ok);
        QVERIFY(first->result.toObject().contains(u"paths"_s));

        pair.agent->error(u"Permission denied"_s);
        QTRY_VERIFY(second->called);
        QVERIFY(!second->ok);
        QCOMPARE(second->error, u"Permission denied"_s);
    }

    void closedPortFailsWhatIsPending()
    {
        Pair pair = makePair();
        QVERIFY(connectAgent(pair));
        auto answer = std::make_shared<Answer>();
        pair.client->sendCommand(u"guest-fstrim"_s, {}, recorder(answer));
        QTRY_COMPARE(pair.agent->held.size(), 1);

        pair.client->setPortOpen(false);
        QVERIFY(answer->called);
        QVERIFY(!answer->ok);
        QCOMPARE(pair.client->status(), GuestAgentClient::Status::Waiting);
        QCOMPARE(pair.client->guestInfo(), GuestAgentClient::GuestInfo{});
    }

    void addressesFromInterfaces()
    {
        const QJsonArray interfaces{
            QJsonObject{{u"name"_s, u"lo"_s}, {u"ip-addresses"_s, QJsonArray{address(u"127.0.0.1"_s), address(u"::1"_s, u"ipv6"_s)}}},
            QJsonObject{
                {u"name"_s, u"eth0"_s},
                {u"ip-addresses"_s,
                 QJsonArray{address(u"fe80::1"_s, u"ipv6"_s), address(u"2001:db8::5"_s, u"ipv6"_s), address(u"192.168.122.5"_s), address(u"169.254.3.4"_s)}}},
            QJsonObject{{u"name"_s, u"eth1"_s}, {u"ip-addresses"_s, QJsonArray{address(u"192.168.122.5"_s), address(u"10.0.2.15"_s)}}},
        };
        QCOMPARE(GuestAgentClient::addressesFromInterfaces(interfaces), (QStringList{u"192.168.122.5"_s, u"10.0.2.15"_s, u"2001:db8::5"_s}));
    }

    // Duplicates were looked for in the whole list: a guest reporting some
    // 190 000 addresses in one reply held the GUI thread for about a minute.
    void manyAddressesAreCut()
    {
        const QStringList addresses = GuestAgentClient::addressesFromInterfaces(manyAddresses(20000));
        QCOMPARE(addresses.size(), GuestAgentClient::kMaxAddresses);
        // IPv4 still comes first.
        QCOMPARE(addresses.first(), u"10.0.0.100"_s);
    }

    void guestInfoKeepsTheFirstAddresses()
    {
        Pair pair = makePair();
        pair.agent->interfaces = manyAddresses(40000);
        QVERIFY(connectAgent(pair));
        QCOMPARE(pair.client->guestInfo().addresses.size(), GuestAgentClient::kMaxAddresses);
    }

    // As when KEMU quits with the VM running: the socket is still connected,
    // and its disconnected() comes from its own destructor, after the
    // client's other members are gone.
    void deletedWhileConnected()
    {
        Pair pair = makePair();
        QVERIFY(connectAgent(pair));
        auto answer = std::make_shared<Answer>();
        pair.client->sendCommand(u"guest-fstrim"_s, {}, recorder(answer));
        QTRY_COMPARE(pair.agent->held.size(), 1);

        QSignalSpy status(pair.client.get(), &GuestAgentClient::statusChanged);
        pair.client.reset();
        QVERIFY(!answer->called);
        QCOMPARE(status.size(), 0);
    }

    // The VM is gone, but nothing has read the end of the stream yet.
    void deletedAfterTheGuestSideClosed()
    {
        Pair pair = makePair();
        QVERIFY(connectAgent(pair));
        auto answer = std::make_shared<Answer>();
        pair.client->sendCommand(u"guest-fstrim"_s, {}, recorder(answer));
        QTRY_COMPARE(pair.agent->held.size(), 1);

        pair.agent->close();
        pair.client.reset();
        QVERIFY(!answer->called);
    }
};

QTEST_GUILESS_MAIN(GuestAgentClientTest)
#include "guestagentclienttest.moc"
