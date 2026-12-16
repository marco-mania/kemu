/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QNetworkDatagram>
#include <QRandomGenerator>
#include <QStringList>
#include <QTest>
#include <QUdpSocket>

#include "netframes.h"
#include "utils/dhcpserver.h"
#include "utils/dnsserver.h"

using namespace NetFrames;
using namespace Qt::StringLiterals;

namespace
{

constexpr quint16 TypeA = 1;
constexpr quint16 TypePtr = 12;
constexpr quint16 TypeMx = 15;
constexpr quint16 TypeTxt = 16;
constexpr quint16 TypeAaaa = 28;
constexpr quint16 TypeAny = 255;

constexpr int NoError = 0;
constexpr int ServFail = 2;
constexpr int NxDomain = 3;
constexpr int Refused = 5;

constexpr quint32 Gateway = ipv4(10, 0, 2, 1);
constexpr quint32 DhcpIp = ipv4(10, 0, 2, 2);
constexpr quint32 DnsIp = ipv4(10, 0, 2, 3);
constexpr quint32 First = ipv4(10, 0, 2, 100);
constexpr quint32 ClientIp = ipv4(10, 0, 2, 150);
constexpr quint16 ClientPort = 40000;
constexpr quint32 Loopback = ipv4(127, 0, 0, 1);

const QString Zone = u"test-net.internal"_s;
const QByteArray DhcpMac = mac("52540000ff02");
const QByteArray DnsMac = mac("52540000ff03");
const QByteArray Web = mac("525400000001");
const QByteArray Db = mac("525400000002");
const QByteArray Client = mac("525400000009");

QByteArray encodeName(const QString &name)
{
    QByteArray encoded;
    for (const QString &label : name.split(u'.', Qt::SkipEmptyParts))
        encoded.append(char(label.size())).append(label.toLatin1());
    return encoded.append(char(0));
}

QString decodeName(const QByteArray &data, qsizetype offset)
{
    QStringList labels;
    while (offset < data.size() && data[offset] != 0) {
        const quint8 length = quint8(data[offset]);
        labels << QString::fromLatin1(data.mid(offset + 1, length));
        offset += 1 + length;
    }
    return labels.join(u'.');
}

QByteArray query(const QString &name, quint16 type, quint16 id = 0x4242, quint16 flags = 0x0100, quint16 qclass = 1)
{
    QByteArray message;
    put16(message, id);
    put16(message, flags);
    put16(message, 1);
    put16(message, 0);
    put16(message, 0);
    put16(message, 0);
    message += encodeName(name);
    put16(message, type);
    put16(message, qclass);
    return message;
}

/// query with an EDNS OPT record announcing udpSize.
QByteArray withEdns(QByteArray message, quint16 udpSize)
{
    set16(message, 10, 1);
    message.append(char(0));
    put16(message, 41);
    put16(message, udpSize);
    put32(message, 0);
    put16(message, 0);
    return message;
}

/// An upstream answer for a query: one A record, or padding up to size.
QByteArray answerTo(const QByteArray &question, quint32 address, qsizetype size = 0)
{
    QByteArray answer = question;
    set16(answer, 2, 0x8180);
    set16(answer, 6, 1);
    put16(answer, 0xc00c);
    put16(answer, TypeA);
    put16(answer, 1);
    put32(answer, 300);
    put16(answer, 4);
    put32(answer, address);
    if (size > answer.size())
        answer += QByteArray(size - answer.size(), 0);
    return answer;
}

/// The MAC of another guest on the network.
QByteArray guest(int index)
{
    return mac("5254000001") + QByteArray(1, char(index));
}

QByteArray queryFrame(const QByteArray &message, const QByteArray &from = Client, quint32 fromIp = ClientIp, quint16 fromPort = ClientPort)
{
    return udpFrame(from, DnsMac, fromIp, DnsIp, fromPort, 53, message);
}

struct Response {
    Udp udp;
    quint16 id = 0;
    quint16 flags = 0;
    quint16 questions = 0;
    quint16 answers = 0;
    quint16 authority = 0;
    quint16 additional = 0;
    QByteArray question; // as the query had it
    QByteArray records; // after the question

    int rcode() const
    {
        return flags & 0x0f;
    }
    bool hasFlag(quint16 flag) const
    {
        return flags & flag;
    }
};

constexpr quint16 Qr = 0x8000;
constexpr quint16 Aa = 0x0400;
constexpr quint16 Tc = 0x0200;
constexpr quint16 Rd = 0x0100;
constexpr quint16 Ra = 0x0080;

Response parseResponse(const QByteArray &frame)
{
    Response response;
    response.udp = parseUdp(frame);
    const QByteArray &dns = response.udp.payload;
    if (!response.udp.valid || dns.size() < 12)
        return response;
    response.id = get16(dns, 0);
    response.flags = get16(dns, 2);
    response.questions = get16(dns, 4);
    response.answers = get16(dns, 6);
    response.authority = get16(dns, 8);
    response.additional = get16(dns, 10);
    qsizetype end = 12;
    while (end < dns.size() && dns[end] != 0)
        end += 1 + quint8(dns[end]);
    end += 1 + 4;
    response.question = dns.mid(12, end - 12);
    response.records = dns.mid(end);
    return response;
}

struct Record {
    quint16 type = 0;
    quint32 ttl = 0;
    QByteArray data;
};

/// The answers of a local response, which all point to the question.
QList<Record> localRecords(const Response &response)
{
    QList<Record> records;
    const QByteArray &bytes = response.records;
    qsizetype pos = 0;
    for (int i = 0; i < response.answers && pos + 12 <= bytes.size(); ++i) {
        if (get16(bytes, pos) != 0xc00c || get16(bytes, pos + 4) != 1)
            return {};
        const quint16 length = get16(bytes, pos + 10);
        records.append({get16(bytes, pos + 2), get32(bytes, pos + 6), bytes.mid(pos + 12, length)});
        pos += 12 + length;
    }
    return pos == bytes.size() ? records : QList<Record>();
}

class Network
{
public:
    explicit Network(bool forwardUpstream = false)
        : dhcp(DhcpMac)
        , dns(DnsMac)
    {
        QObject::connect(&dns, &VirtualSwitchPort::frameReady, &dns, [this](const QByteArray &frame) {
            sent.append(frame);
        });
        dhcp.configure(Gateway, DhcpIp, 24, First, First + 10, DnsIp);
        dns.configure(DnsIp, Zone, forwardUpstream);
        dns.setDhcpServer(&dhcp);
    }

    void lease(const QByteArray &client, quint32 address)
    {
        dhcp.receiveFrame(dhcpFrame({.type = 1, .clientMac = client, .requestedIp = address}));
        dhcp.receiveFrame(dhcpFrame({.type = 3, .clientMac = client, .requestedIp = address}));
        QCOMPARE(dhcp.leaseIpForMac(client), address);
    }

    QList<QByteArray> deliver(const QByteArray &frame)
    {
        sent.clear();
        dns.receiveFrame(frame);
        return sent;
    }

    /// The one response to message, or an invalid one if none or several.
    Response ask(const QByteArray &message)
    {
        const QList<QByteArray> responses = deliver(queryFrame(message));
        return responses.size() == 1 ? parseResponse(responses.constFirst()) : Response();
    }

    DhcpServer dhcp;
    DnsServer dns;
    QList<QByteArray> sent;
};

/// A resolver on the loopback interface, standing in for the host's.
class Upstream
{
public:
    Upstream()
    {
        socket.bind(QHostAddress(Loopback), 0);
    }

    void attach(DnsServer &dns)
    {
        dns.setUpstreamResolver(Loopback, socket.localPort());
    }

    QList<QNetworkDatagram> take()
    {
        QList<QNetworkDatagram> datagrams;
        while (socket.hasPendingDatagrams())
            datagrams.append(socket.receiveDatagram());
        return datagrams;
    }

    /// Waits for exactly one query.
    QNetworkDatagram next()
    {
        if (!socket.hasPendingDatagrams() && !socket.waitForReadyRead(2000))
            return {};
        const QList<QNetworkDatagram> datagrams = take();
        return datagrams.size() == 1 ? datagrams.constFirst() : QNetworkDatagram();
    }

    void reply(const QNetworkDatagram &to, const QByteArray &answer)
    {
        socket.writeDatagram(answer, to.senderAddress(), quint16(to.senderPort()));
    }

    QUdpSocket socket;
};

} // namespace

class DnsServerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void leasedHostHasAnARecord()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);

        const QByteArray message = query(u"web.test-net.internal"_s, TypeA, 0x1234);
        const Response response = network.ask(message);
        QVERIFY(response.udp.valid);
        QCOMPARE(response.udp.dstMac, Client);
        QCOMPARE(response.udp.srcMac, DnsMac);
        QCOMPARE(response.udp.srcIp, DnsIp);
        QCOMPARE(response.udp.dstIp, ClientIp);
        QCOMPARE(response.udp.srcPort, 53);
        QCOMPARE(response.udp.dstPort, ClientPort);

        QCOMPARE(response.id, 0x1234);
        QVERIFY(response.hasFlag(Qr));
        QVERIFY(response.hasFlag(Aa));
        QVERIFY(response.hasFlag(Rd));
        QVERIFY(!response.hasFlag(Ra));
        QCOMPARE(response.rcode(), NoError);
        QCOMPARE(response.questions, 1);
        QCOMPARE(response.answers, 1);
        QCOMPARE(response.authority, 0);
        QCOMPARE(response.additional, 0);
        QCOMPARE(response.question, message.mid(12));

        const QList<Record> records = localRecords(response);
        QCOMPARE(records.size(), 1);
        QCOMPARE(records[0].type, TypeA);
        QCOMPARE(records[0].ttl, 30u);
        QCOMPARE(records[0].data.size(), 4);
        QCOMPARE(get32(records[0].data, 0), First);
    }

    void namesAreCaseInsensitive()
    {
        Network network;
        network.dns.addHost(u"Web"_s, Web);
        network.lease(Web, First);
        const QByteArray message = query(u"WEB.Test-Net.INTERNAL"_s, TypeA);
        const Response response = network.ask(message);
        QCOMPARE(response.rcode(), NoError);
        QCOMPARE(response.answers, 1);
        QCOMPARE(response.question, message.mid(12)); // case kept, for 0x20 checks
    }

    void anyGetsTheARecord()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        for (const quint16 qclass : {1, 255}) {
            const Response response = network.ask(query(u"web.test-net.internal"_s, TypeAny, 1, 0, qclass));
            const QList<Record> records = localRecords(response);
            QCOMPARE(records.size(), 1);
            QCOMPARE(records[0].type, TypeA);
            QVERIFY(!response.hasFlag(Rd));
        }
    }

    void otherTypesGetNoData_data()
    {
        QTest::addColumn<quint16>("type");
        QTest::newRow("AAAA") << TypeAaaa;
        QTest::newRow("MX") << TypeMx;
        QTest::newRow("TXT") << TypeTxt;
    }

    void otherTypesGetNoData()
    {
        QFETCH(quint16, type);
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        const Response response = network.ask(query(u"web.test-net.internal"_s, type));
        QCOMPARE(response.rcode(), NoError);
        QVERIFY(response.hasFlag(Aa));
        QCOMPARE(response.answers, 0);
        QVERIFY(response.records.isEmpty());
    }

    void unknownNamesAreNxdomain_data()
    {
        QTest::addColumn<QString>("name");
        QTest::newRow("unknown host") << u"nope.test-net.internal"_s;
        QTest::newRow("below a host") << u"www.web.test-net.internal"_s;
        QTest::newRow("removed host") << u"old.test-net.internal"_s;
    }

    void unknownNamesAreNxdomain()
    {
        QFETCH(QString, name);
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        network.dns.addHost(u"old"_s, Db);
        network.lease(Db, First + 1);
        network.dns.removeHost(Db);

        const Response response = network.ask(query(name, TypeA));
        QCOMPARE(response.rcode(), NxDomain);
        QVERIFY(response.hasFlag(Aa));
        QCOMPARE(response.answers, 0);
    }

    void zoneApexGetsNoData_data()
    {
        QTest::addColumn<quint16>("type");
        QTest::newRow("A") << TypeA;
        QTest::newRow("AAAA") << TypeAaaa;
        QTest::newRow("ANY") << TypeAny;
        QTest::newRow("MX") << TypeMx;
    }

    void zoneApexGetsNoData()
    {
        // NXDOMAIN would tell resolvers that no host exists (RFC 8020).
        QFETCH(quint16, type);
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        const Response response = network.ask(query(u"Test-Net.Internal"_s, type));
        QCOMPARE(response.rcode(), NoError);
        QVERIFY(response.hasFlag(Aa));
        QCOMPARE(response.answers, 0);
    }

    void hostWithoutLeaseGetsNoData()
    {
        Network network;
        network.dns.addHost(u"db"_s, Db);
        const Response response = network.ask(query(u"db.test-net.internal"_s, TypeA));
        QCOMPARE(response.rcode(), NoError);
        QCOMPARE(response.answers, 0);
    }

    void releasedLeaseIsNoLongerResolved()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        network.dhcp.receiveFrame(dhcpFrame({.type = 7, .clientMac = Web, .ciaddr = First}));
        QCOMPARE(network.ask(query(u"web.test-net.internal"_s, TypeA)).answers, 0);
        QCOMPARE(network.ask(query(u"100.2.0.10.in-addr.arpa"_s, TypePtr)).rcode(), Refused);
    }

    void ptrNamesTheLeasedHost()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.dns.addHost(u"db"_s, Db);
        network.lease(Web, First);
        network.lease(Db, First + 1);

        const Response response = network.ask(query(u"101.2.0.10.in-addr.arpa"_s, TypePtr));
        QCOMPARE(response.rcode(), NoError);
        QVERIFY(response.hasFlag(Aa));
        const QList<Record> records = localRecords(response);
        QCOMPARE(records.size(), 1);
        QCOMPARE(records[0].type, TypePtr);
        QCOMPARE(records[0].data, encodeName(u"db.test-net.internal"_s));
        QCOMPARE(decodeName(records[0].data, 0), u"db.test-net.internal"_s);
    }

    void otherPtrNamesAreForwarded_data()
    {
        QTest::addColumn<QString>("name");
        QTest::newRow("no lease") << u"105.2.0.10.in-addr.arpa"_s;
        QTest::newRow("three parts") << u"2.0.10.in-addr.arpa"_s;
        QTest::newRow("five parts") << u"1.100.2.0.10.in-addr.arpa"_s;
        QTest::newRow("part above 255") << u"356.2.0.10.in-addr.arpa"_s;
        QTest::newRow("not a number") << u"x.2.0.10.in-addr.arpa"_s;
        QTest::newRow("IPv6") << u"1.0.0.0.ip6.arpa"_s;
    }

    void otherPtrNamesAreForwarded()
    {
        QFETCH(QString, name);
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        QCOMPARE(network.ask(query(name, TypePtr)).rcode(), Refused);
    }

    void isolatedNetworksRefuseOtherNames()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        const QList<QByteArray> messages{
            query(u"kde.org"_s, TypeA, 0x7777),
            query(u"internal"_s, TypeA, 0x7777),
            query(u"web.test-net.internal"_s, TypeA, 0x7777, 0x0100, 3), // class CHAOS
        };
        for (const QByteArray &message : messages) {
            const Response response = network.ask(message);
            QCOMPARE(response.id, 0x7777);
            QVERIFY(response.hasFlag(Qr));
            QVERIFY(response.hasFlag(Rd));
            QVERIFY(!response.hasFlag(Aa));
            QVERIFY(!response.hasFlag(Ra));
            QCOMPARE(response.rcode(), Refused);
            QCOMPARE(response.answers, 0);
        }
    }

    void localAnswersDropTheQueryEdns()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        const Response response = network.ask(withEdns(query(u"web.test-net.internal"_s, TypeA), 4096));
        QCOMPARE(response.additional, 0);
        QCOMPARE(localRecords(response).size(), 1);
    }

    void withoutDhcpNoHostResolves()
    {
        DnsServer dns(DnsMac);
        QList<QByteArray> sent;
        connect(&dns, &VirtualSwitchPort::frameReady, this, [&](const QByteArray &frame) {
            sent.append(frame);
        });
        dns.configure(DnsIp, Zone, false);
        dns.addHost(u"web"_s, Web);
        dns.receiveFrame(queryFrame(query(u"web.test-net.internal"_s, TypeA)));
        QCOMPARE(sent.size(), 1);
        QCOMPARE(parseResponse(sent.constFirst()).answers, 0);
    }

    void malformedQueriesAreIgnored_data()
    {
        QTest::addColumn<QByteArray>("message");
        const QByteArray header = query(u"web.test-net.internal"_s, TypeA).first(12);
        const QByteArray typeAndClass = QByteArray::fromHex("00010001");

        QTest::newRow("response") << query(u"kde.org"_s, TypeA, 1, 0x8100);
        QByteArray none = query(u"kde.org"_s, TypeA);
        set16(none, 4, 0);
        QTest::newRow("no question") << none;
        QByteArray two = query(u"kde.org"_s, TypeA);
        set16(two, 4, 2);
        QTest::newRow("two questions") << two;
        QTest::newRow("header only") << header;
        QTest::newRow("label past the end") << header + QByteArray::fromHex("0a6b6465");
        QTest::newRow("no terminating label") << header + QByteArray::fromHex("036b6465");
        QTest::newRow("no type") << header + encodeName(u"kde.org"_s);
        QTest::newRow("half a type") << header + encodeName(u"kde.org"_s) + QByteArray::fromHex("000100");
        QTest::newRow("pointer to itself") << header + QByteArray::fromHex("c00c") + typeAndClass;
        QTest::newRow("pointer loop") << header + QByteArray::fromHex("0161c00c") + typeAndClass;
        QTest::newRow("pointer past the end") << header + QByteArray::fromHex("c0ff") + typeAndClass;
        QTest::newRow("half a pointer") << header + QByteArray::fromHex("c0");
        // "web" and a pointer to the zone behind the question, which in the
        // echoed question would point into the answer.
        QTest::newRow("compressed name") << header + QByteArray::fromHex("03776562c016") + typeAndClass + encodeName(Zone);
        QTest::newRow("reserved label type") << header + QByteArray::fromHex("40") + typeAndClass;
        QTest::newRow("shorter than a header") << header.first(11);
    }

    void malformedQueriesAreIgnored()
    {
        QFETCH(QByteArray, message);
        Network network;
        QVERIFY(network.deliver(queryFrame(message)).isEmpty());
    }

    void otherTrafficIsIgnored()
    {
        Network network;
        const QByteArray message = query(u"kde.org"_s, TypeA);
        QVERIFY(network.deliver(udpFrame(Client, DnsMac, ClientIp, Gateway, ClientPort, 53, message)).isEmpty());
        QVERIFY(network.deliver(udpFrame(Client, DnsMac, ClientIp, DnsIp, ClientPort, 5353, message)).isEmpty());
        QVERIFY(network.deliver(udpFrame(Client, DnsMac, ClientIp, DnsIp, ClientPort, 53, message, 6)).isEmpty());
        QByteArray shortHeader = queryFrame(message);
        shortHeader[14] = char(0x44);
        QVERIFY(network.deliver(shortHeader).isEmpty());
        QByteArray longHeader = queryFrame(message);
        longHeader[14] = char(0x4f);
        QVERIFY(network.deliver(longHeader).isEmpty());

        DnsServer unconfigured(DnsMac);
        QList<QByteArray> sent;
        connect(&unconfigured, &VirtualSwitchPort::frameReady, this, [&](const QByteArray &frame) {
            sent.append(frame);
        });
        unconfigured.receiveFrame(udpFrame(Client, DnsMac, ClientIp, 0, ClientPort, 53, message));
        QVERIFY(sent.isEmpty());
    }

    void inconsistentHeadersAreIgnored_data()
    {
        QTest::addColumn<qsizetype>("offset");
        QTest::addColumn<quint16>("value");
        const qsizetype size = queryFrame(query(u"kde.org"_s, TypeA)).size();
        const quint16 ipLength = quint16(size - 14);
        const quint16 udpLength = quint16(size - 14 - 20);
        QTest::newRow("IPv6 version") << qsizetype(14) << quint16(0x6500);
        QTest::newRow("IP length past the frame") << qsizetype(16) << quint16(ipLength + 1);
        QTest::newRow("IP length below the headers") << qsizetype(16) << quint16(20 + 8 + 11);
        QTest::newRow("more fragments") << qsizetype(20) << quint16(0x2000);
        QTest::newRow("fragment offset") << qsizetype(20) << quint16(0x0001);
        QTest::newRow("UDP length past the packet") << qsizetype(38) << quint16(udpLength + 1);
        QTest::newRow("UDP length below the headers") << qsizetype(38) << quint16(8 + 11);
        QTest::newRow("UDP length below the question") << qsizetype(38) << quint16(udpLength - 1);
    }

    void inconsistentHeadersAreIgnored()
    {
        QFETCH(qsizetype, offset);
        QFETCH(quint16, value);
        Network network;
        QByteArray frame = queryFrame(query(u"kde.org"_s, TypeA));
        set16(frame, offset, value);
        QVERIFY(network.deliver(frame).isEmpty());
    }

    void paddingIsNotForwarded()
    {
        const QByteArray message = query(u"kde.org"_s, TypeA, 0x3333);
        const QByteArray padded = queryFrame(message) + QByteArray(16, 0);

        Network isolated;
        const QList<QByteArray> sent = isolated.deliver(padded);
        QCOMPARE(sent.size(), 1);
        const Response refused = parseResponse(sent.constFirst());
        QCOMPARE(refused.rcode(), Refused);
        QCOMPARE(refused.udp.payload.size(), message.size());

        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        QVERIFY(network.deliver(padded).isEmpty());
        const QNetworkDatagram forwarded = upstream.next();
        QVERIFY(forwarded.isValid());
        QCOMPARE(forwarded.data().mid(2), message.mid(2));
    }

    void dontFragmentIsAccepted()
    {
        // Linux sets it on UDP.
        Network network;
        QByteArray frame = queryFrame(query(u"kde.org"_s, TypeA));
        set16(frame, 20, 0x4000);
        const QList<QByteArray> sent = network.deliver(frame);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(parseResponse(sent.constFirst()).rcode(), Refused);
    }

    void everyTruncationIsSafe()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        const QByteArray frame = queryFrame(withEdns(query(u"web.test-net.internal"_s, TypeA), 1232));
        for (qsizetype size = 0; size < frame.size(); ++size) {
            for (const QByteArray &response : network.deliver(frame.first(size)))
                QVERIFY(parseUdp(response).valid);
        }
    }

    void randomQueriesAreSafe()
    {
        Network network;
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        QRandomGenerator random(20261216);
        // Mostly bytes that make up names and pointers.
        const QByteArray common = QByteArray::fromHex("000102030c3fc0c1ff616263");
        for (int i = 0; i < 5000; ++i) {
            QByteArray message = query(QString(), TypeA, quint16(i), quint16(random.bounded(0x8000)));
            message.truncate(12);
            const int length = int(random.bounded(64));
            for (int j = 0; j < length; ++j)
                message.append(random.bounded(4) ? common.at(random.bounded(common.size())) : char(random.bounded(256)));
            for (const QByteArray &response : network.deliver(queryFrame(message))) {
                const Response parsed = parseResponse(response);
                QVERIFY(parsed.udp.valid);
                QCOMPARE(parsed.id, quint16(i));
            }
        }
    }

    void arpForTheServerIsAnswered()
    {
        Network network;
        const QList<QByteArray> replies = network.deliver(arpRequest(Client, ClientIp, DnsIp));
        QCOMPARE(replies.size(), 1);
        const QByteArray &reply = replies.constFirst();
        QCOMPARE(reply.first(6), Client);
        QCOMPARE(get16(reply, 20), 2);
        QCOMPARE(reply.mid(22, 6), DnsMac);
        QCOMPARE(get32(reply, 28), DnsIp);
        QCOMPARE(get32(reply, 38), ClientIp);

        QVERIFY(network.deliver(arpRequest(Client, ClientIp, DhcpIp)).isEmpty());
        QVERIFY(network.deliver(arpFrame(2, Client, ClientIp, DnsIp)).isEmpty());
    }

    void forwardingWithoutResolverIsServfail()
    {
        Network network(true);
        network.dns.setUpstreamResolver(0, 0);
        const Response response = network.ask(query(u"kde.org"_s, TypeA, 0x5151));
        QCOMPARE(response.id, 0x5151);
        QCOMPARE(response.rcode(), ServFail);
    }

    void isolatedNetworksIgnoreAResolver()
    {
        Network network;
        Upstream upstream;
        upstream.attach(network.dns);
        QCOMPARE(network.ask(query(u"kde.org"_s, TypeA)).rcode(), Refused);
        QVERIFY(!upstream.socket.waitForReadyRead(100));
    }

    void queriesAreRelayedWithOwnIds()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);

        // Two guests that happen to use the same id.
        const QByteArray other = mac("52540000000a");
        const QByteArray message = query(u"kde.org"_s, TypeA, 0x0101);
        QVERIFY(network.deliver(queryFrame(message)).isEmpty());
        const QNetworkDatagram first = upstream.next();
        QVERIFY(first.isValid());
        QVERIFY(network.deliver(queryFrame(message, other, ClientIp + 1, 50000)).isEmpty());
        const QNetworkDatagram second = upstream.next();
        QVERIFY(second.isValid());

        QCOMPARE(first.data().mid(2), message.mid(2));
        QCOMPARE(second.data().mid(2), message.mid(2));
        QVERIFY(get16(first.data(), 0) != get16(second.data(), 0));

        // Each answer goes back to its guest, with the guest's id.
        const QByteArray answer = answerTo(second.data(), ipv4(203, 0, 113, 7));
        upstream.reply(second, answer);
        QTRY_COMPARE(network.sent.size(), 1);
        Response response = parseResponse(network.sent.constFirst());
        QCOMPARE(response.udp.dstMac, other);
        QCOMPARE(response.udp.dstIp, ClientIp + 1);
        QCOMPARE(response.udp.dstPort, 50000);
        QCOMPARE(response.udp.srcIp, DnsIp);
        QCOMPARE(response.id, 0x0101);
        QCOMPARE(response.udp.payload.mid(2), answer.mid(2));

        network.sent.clear();
        upstream.reply(first, answerTo(first.data(), ipv4(203, 0, 113, 8)));
        QTRY_COMPARE(network.sent.size(), 1);
        response = parseResponse(network.sent.constFirst());
        QCOMPARE(response.udp.dstMac, Client);
        QCOMPARE(response.udp.dstPort, ClientPort);
        QCOMPARE(response.id, 0x0101);
    }

    void localAnswersOfferRecursion()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        network.dns.addHost(u"web"_s, Web);
        network.lease(Web, First);
        const Response response = network.ask(query(u"web.test-net.internal"_s, TypeA));
        QVERIFY(response.hasFlag(Ra));
        QCOMPARE(response.answers, 1);
        QVERIFY(!upstream.socket.waitForReadyRead(100));
    }

    void answersMustMatchTheQuery()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        QVERIFY(network.deliver(queryFrame(query(u"kde.org"_s, TypeA))).isEmpty());
        const QNetworkDatagram forwarded = upstream.next();
        QVERIFY(forwarded.isValid());
        const QByteArray answer = answerTo(forwarded.data(), ipv4(203, 0, 113, 7));

        QByteArray wrongId = answer;
        set16(wrongId, 0, get16(answer, 0) ^ 1);
        upstream.reply(forwarded, wrongId);
        upstream.reply(forwarded, answerTo(query(u"evil.org"_s, TypeA, get16(answer, 0)), ipv4(203, 0, 113, 66)));
        upstream.reply(forwarded, answerTo(query(u"kde.org"_s, TypeAaaa, get16(answer, 0)), ipv4(203, 0, 113, 66)));
        upstream.reply(forwarded, answer.first(11));
        QTest::qWait(100);
        QVERIFY(network.sent.isEmpty());

        upstream.reply(forwarded, answer);
        QTRY_COMPARE(network.sent.size(), 1);
        upstream.reply(forwarded, answer); // a second time, after it was used
        QTest::qWait(100);
        QCOMPARE(network.sent.size(), 1);
    }

    void answersFromOtherSendersAreIgnored()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        QVERIFY(network.deliver(queryFrame(query(u"kde.org"_s, TypeA))).isEmpty());
        const QNetworkDatagram forwarded = upstream.next();
        QVERIFY(forwarded.isValid());
        const QByteArray answer = answerTo(forwarded.data(), ipv4(203, 0, 113, 66));

        QUdpSocket otherPort;
        QVERIFY(otherPort.bind(QHostAddress(Loopback), 0));
        otherPort.writeDatagram(answer, forwarded.senderAddress(), quint16(forwarded.senderPort()));
        QUdpSocket otherAddress;
        if (otherAddress.bind(QHostAddress(ipv4(127, 0, 0, 2)), upstream.socket.localPort()))
            otherAddress.writeDatagram(answer, forwarded.senderAddress(), quint16(forwarded.senderPort()));
        QTest::qWait(100);
        QVERIFY(network.sent.isEmpty());

        upstream.reply(forwarded, answer);
        QTRY_COMPARE(network.sent.size(), 1);
    }

    void largeAnswersAreTruncated()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        const QByteArray message = query(u"kde.org"_s, TypeTxt, 0x2222);
        QVERIFY(network.deliver(queryFrame(message)).isEmpty());
        const QNetworkDatagram forwarded = upstream.next();
        QVERIFY(forwarded.isValid());

        // Fits into one frame: relayed as it is.
        upstream.reply(forwarded, answerTo(forwarded.data(), ipv4(203, 0, 113, 7), 1500 - 20 - 8));
        QTRY_COMPARE(network.sent.size(), 1);
        QCOMPARE(network.sent.constFirst().size(), 14 + 1500);

        network.sent.clear();
        QVERIFY(network.deliver(queryFrame(message)).isEmpty());
        const QNetworkDatagram again = upstream.next();
        QVERIFY(again.isValid());
        upstream.reply(again, answerTo(again.data(), ipv4(203, 0, 113, 7), 1500 - 20 - 8 + 1));
        QTRY_COMPARE(network.sent.size(), 1);
        const Response response = parseResponse(network.sent.constFirst());
        QVERIFY(response.udp.valid);
        QCOMPARE(response.id, 0x2222);
        QVERIFY(response.hasFlag(Tc));
        QCOMPARE(response.questions, 1);
        QCOMPARE(response.answers, 0);
        QCOMPARE(response.authority, 0);
        QCOMPARE(response.additional, 0);
        QCOMPARE(response.question, message.mid(12));
        QVERIFY(response.records.isEmpty());
    }

    void ednsPayloadSizeIsClamped_data()
    {
        QTest::addColumn<quint16>("announced");
        QTest::addColumn<quint16>("forwarded");
        QTest::newRow("4096") << quint16(4096) << quint16(1232);
        QTest::newRow("1233") << quint16(1233) << quint16(1232);
        QTest::newRow("1232") << quint16(1232) << quint16(1232);
        QTest::newRow("512") << quint16(512) << quint16(512);
    }

    void ednsPayloadSizeIsClamped()
    {
        QFETCH(quint16, announced);
        QFETCH(quint16, forwarded);
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        const QByteArray message = withEdns(query(u"kde.org"_s, TypeA), announced);
        QVERIFY(network.deliver(queryFrame(message)).isEmpty());
        const QNetworkDatagram datagram = upstream.next();
        QVERIFY(datagram.isValid());
        QCOMPARE(datagram.data().size(), message.size());
        QCOMPARE(get16(datagram.data(), datagram.data().size() - 8), forwarded);
    }

    void oneGuestCannotTakeAllSlots()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        QList<QNetworkDatagram> received;
        for (int i = 0; i < 129; ++i) {
            network.deliver(queryFrame(query(u"host%1.example"_s.arg(i), TypeA, quint16(i))));
            received += upstream.take();
        }
        QTRY_COMPARE((received += upstream.take(), received.size()), 128);
        QTest::qWait(50);
        QCOMPARE(upstream.take().size(), 0);

        // Another guest still gets through.
        network.deliver(queryFrame(query(u"other.example"_s, TypeA), guest(1), ClientIp + 1));
        QVERIFY(upstream.next().isValid());

        // An answered query makes room for the next.
        upstream.reply(received.constFirst(), answerTo(received.constFirst().data(), ipv4(203, 0, 113, 7)));
        QTRY_COMPARE(network.sent.size(), 1);
        network.deliver(queryFrame(query(u"late.example"_s, TypeA)));
        QVERIFY(upstream.next().isValid());
    }

    void pendingQueriesAreBounded()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        QList<QNetworkDatagram> received;
        for (int i = 0; i < 4 * 128; ++i) {
            network.deliver(queryFrame(query(u"host%1.example"_s.arg(i), TypeA, quint16(i)), guest(i / 128), ClientIp + i / 128));
            received += upstream.take();
        }
        QTRY_COMPARE_WITH_TIMEOUT((received += upstream.take(), received.size()), 512, 5000);

        network.deliver(queryFrame(query(u"fifth.example"_s, TypeA), guest(4), ClientIp + 4));
        QTest::qWait(50);
        QCOMPARE(upstream.take().size(), 0);
        QVERIFY(network.sent.isEmpty());

        upstream.reply(received.constFirst(), answerTo(received.constFirst().data(), ipv4(203, 0, 113, 7)));
        QTRY_COMPARE(network.sent.size(), 1);
        network.deliver(queryFrame(query(u"fifth.example"_s, TypeA), guest(4), ClientIp + 4));
        QVERIFY(upstream.next().isValid());
    }

    void unansweredQueriesFreeTheirSlots()
    {
        Network network(true);
        Upstream upstream;
        upstream.attach(network.dns);
        int received = 0;
        for (int i = 0; i < 128; ++i) {
            network.deliver(queryFrame(query(u"host%1.example"_s.arg(i), TypeA, quint16(i))));
            received += int(upstream.take().size());
        }
        QTRY_COMPARE((received += int(upstream.take().size()), received), 128);
        network.deliver(queryFrame(query(u"again.example"_s, TypeA)));
        QTest::qWait(50);
        QCOMPARE(upstream.take().size(), 0);

        // After the upstream timeout of 4 s, the guest may ask again.
        QTest::qWait(4300);
        network.deliver(queryFrame(query(u"again.example"_s, TypeA)));
        QVERIFY(upstream.next().isValid());
    }
};

QTEST_GUILESS_MAIN(DnsServerTest)

#include "dnsservertest.moc"
