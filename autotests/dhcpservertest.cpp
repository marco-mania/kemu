/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QHash>
#include <QRandomGenerator>
#include <QTest>

#include "netframes.h"
#include "utils/dhcpserver.h"

using namespace NetFrames;
using namespace Qt::StringLiterals;

namespace
{

constexpr quint8 Discover = 1;
constexpr quint8 Offer = 2;
constexpr quint8 Request = 3;
constexpr quint8 Decline = 4;
constexpr quint8 Ack = 5;
constexpr quint8 Nak = 6;
constexpr quint8 Release = 7;

constexpr quint32 Gateway = ipv4(10, 0, 2, 1);
constexpr quint32 ServerIp = ipv4(10, 0, 2, 2);
constexpr quint32 DnsIp = ipv4(10, 0, 2, 3);
constexpr quint32 First = ipv4(10, 0, 2, 100);
constexpr quint32 Last = ipv4(10, 0, 2, 110);

const QByteArray ServerMac = mac("52540000ff02");
const QByteArray A = mac("525400000001");
const QByteArray B = mac("525400000002");
const QByteArray C = mac("525400000003");

// Where the fields of dhcpFrame() lie.
constexpr qsizetype BootpAt = 14 + 20 + 8;

struct Reply {
    Udp udp;
    quint8 op = 0;
    quint32 xid = 0;
    quint16 flags = 0;
    quint32 yiaddr = 0;
    quint32 siaddr = 0;
    QByteArray chaddr;
    QHash<quint8, QByteArray> options;

    quint8 type() const
    {
        const QByteArray value = options.value(53);
        return value.size() == 1 ? quint8(value[0]) : 0;
    }
    quint32 option32(quint8 code) const
    {
        const QByteArray value = options.value(code);
        return value.size() == 4 ? get32(value, 0) : 0;
    }
};

Reply parseReply(const QByteArray &frame)
{
    Reply reply;
    reply.udp = parseUdp(frame);
    const QByteArray &bootp = reply.udp.payload;
    if (!reply.udp.valid || bootp.size() < 241 || get32(bootp, 236) != 0x63825363)
        return reply;
    reply.op = quint8(bootp[0]);
    reply.xid = get32(bootp, 4);
    reply.flags = get16(bootp, 10);
    reply.yiaddr = get32(bootp, 16);
    reply.siaddr = get32(bootp, 20);
    reply.chaddr = bootp.mid(28, 16);
    for (qsizetype pos = 240; pos < bootp.size() && quint8(bootp[pos]) != 255;) {
        const quint8 code = quint8(bootp[pos]);
        const quint8 length = quint8(bootp.at(pos + 1));
        reply.options.insert(code, bootp.mid(pos + 2, length));
        pos += 2 + length;
    }
    return reply;
}

class Network
{
public:
    explicit Network(quint32 rangeStart = First, quint32 rangeEnd = Last, const QList<quint32> &reserved = {})
        : server(ServerMac)
    {
        QObject::connect(&server, &VirtualSwitchPort::frameReady, &server, [this](const QByteArray &frame) {
            sent.append(frame);
        });
        server.configure(Gateway, ServerIp, 24, rangeStart, rangeEnd, DnsIp, reserved);
    }

    QList<QByteArray> deliver(const QByteArray &frame)
    {
        sent.clear();
        server.receiveFrame(frame);
        return sent;
    }

    /// The one reply to message, or an invalid one if none or several.
    Reply exchange(const DhcpMessage &message)
    {
        const QList<QByteArray> replies = deliver(dhcpFrame(message));
        return replies.size() == 1 ? parseReply(replies.constFirst()) : Reply();
    }

    /// DISCOVER and REQUEST of what was offered, 0 if not ACKed.
    quint32 lease(const QByteArray &client, quint32 wanted = 0)
    {
        const Reply offer = exchange({.type = Discover, .clientMac = client, .requestedIp = wanted});
        if (offer.type() != Offer)
            return 0;
        const Reply ack = exchange({.type = Request, .clientMac = client, .requestedIp = offer.yiaddr});
        return ack.type() == Ack ? ack.yiaddr : 0;
    }

    DhcpServer server;
    QList<QByteArray> sent;
};

QByteArray discover()
{
    return dhcpFrame({.type = Discover, .clientMac = A});
}

/// A frame from A around this BOOTP message, with the lengths to match.
QByteArray fromBootp(const QByteArray &bootp)
{
    return udpFrame(A, BroadcastMac, 0, 0xffffffffu, 68, 67, bootp);
}

/// A DISCOVER from A with exactly these options after the magic cookie.
QByteArray withOptions(const QByteArray &options)
{
    return fromBootp(discover().mid(BootpAt, 240) + options);
}

} // namespace

class DhcpServerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void offerCarriesTheNetworkSettings()
    {
        Network network;
        const Reply offer = network.exchange({.type = Discover, .clientMac = A, .xid = 0x01020304});
        QVERIFY(offer.udp.valid);
        QCOMPARE(offer.type(), Offer);
        QCOMPARE(offer.op, 2);
        QCOMPARE(offer.xid, 0x01020304u);
        QCOMPARE(offer.chaddr, A + QByteArray(10, 0));
        QCOMPARE(offer.yiaddr, First);
        QCOMPARE(offer.siaddr, ServerIp);
        QCOMPARE(offer.option32(54), ServerIp);
        QCOMPARE(offer.option32(51), 12u * 60 * 60);
        QCOMPARE(offer.option32(1), ipv4(255, 255, 255, 0));
        QCOMPARE(offer.option32(3), Gateway);
        QCOMPARE(offer.option32(6), DnsIp);
        QVERIFY(!offer.options.contains(15));
        QVERIFY(!offer.options.contains(119));

        // Unicast to the client's MAC: it owns no address yet.
        QCOMPARE(offer.udp.dstMac, A);
        QCOMPARE(offer.udp.srcMac, ServerMac);
        QCOMPARE(offer.udp.srcIp, ServerIp);
        QCOMPARE(offer.udp.dstIp, First);
        QCOMPARE(offer.udp.srcPort, 67);
        QCOMPARE(offer.udp.dstPort, 68);
    }

    void broadcastFlagGetsABroadcast()
    {
        Network network;
        const Reply offer = network.exchange({.type = Discover, .clientMac = A, .flags = 0x8000});
        QCOMPARE(offer.type(), Offer);
        QCOMPARE(offer.flags, 0x8000);
        QCOMPARE(offer.udp.dstMac, BroadcastMac);
        QCOMPARE(offer.udp.dstIp, 0xffffffffu);
    }

    void requestIsAcked()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        QCOMPARE(network.server.leaseIpForMac(A), First);
        QCOMPARE(network.server.leaseIpForMac(B), 0u);
    }

    void addressesStayWithTheirClient()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        QCOMPARE(network.lease(B), First + 1);
        QCOMPARE(network.lease(A), First);
        QCOMPARE(network.lease(B, First), First + 1);
    }

    void freeRequestedAddressIsOffered()
    {
        Network network;
        QCOMPARE(network.lease(A, First + 5), First + 5);
        QCOMPARE(network.lease(B, First + 5), First);
        QCOMPARE(network.lease(C, ipv4(192, 168, 1, 5)), First + 1);
    }

    void reservedAddressesAreNeverLeased()
    {
        const quint32 reserved = ipv4(10, 0, 2, 4);
        Network network(Gateway, ipv4(10, 0, 2, 5), {reserved});
        QCOMPARE(network.lease(A, Gateway), ipv4(10, 0, 2, 5));
        for (const quint32 address : {Gateway, ServerIp, DnsIp, reserved})
            QCOMPARE(network.exchange({.type = Request, .clientMac = B, .requestedIp = address}).type(), Nak);
        QVERIFY(network.deliver(dhcpFrame({.type = Discover, .clientMac = B})).isEmpty());
    }

    void exhaustedPoolGetsNoOffer()
    {
        Network network(First, First + 1);
        QCOMPARE(network.lease(A), First);
        QCOMPARE(network.lease(B), First + 1);
        QVERIFY(network.deliver(dhcpFrame({.type = Discover, .clientMac = C})).isEmpty());
        QCOMPARE(network.server.leaseIpForMac(C), 0u);
    }

    void poolAtTheEndOfTheAddressSpace()
    {
        // The search must not wrap around to 0.0.0.0 and loop.
        Network network(0xfffffffeu, 0xffffffffu, {0xfffffffeu, 0xffffffffu});
        QVERIFY(network.deliver(discover()).isEmpty());

        Network open(0xfffffffeu, 0xffffffffu);
        QCOMPARE(open.lease(A), 0xfffffffeu);
        QCOMPARE(open.lease(B), 0xffffffffu);
        QVERIFY(open.deliver(dhcpFrame({.type = Discover, .clientMac = C})).isEmpty());
    }

    void requestForAnotherClientsAddressIsNaked()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        const Reply nak = network.exchange({.type = Request, .clientMac = B, .requestedIp = First});
        QCOMPARE(nak.type(), Nak);
        QCOMPARE(nak.yiaddr, 0u);
        QCOMPARE(nak.udp.dstMac, BroadcastMac);
        QCOMPARE(nak.udp.dstIp, 0xffffffffu);
        QCOMPARE(network.server.leaseIpForMac(A), First);
        QCOMPARE(network.server.leaseIpForMac(B), 0u);
    }

    void requestOutsideThePoolIsNaked_data()
    {
        QTest::addColumn<quint32>("requested");
        QTest::addColumn<quint32>("ciaddr");
        QTest::newRow("below the pool") << ipv4(10, 0, 2, 50) << 0u;
        QTest::newRow("above the pool") << Last + 1 << 0u;
        QTest::newRow("other network") << ipv4(192, 168, 1, 100) << 0u;
        QTest::newRow("renewal outside") << 0u << ipv4(10, 0, 2, 50);
        QTest::newRow("no address") << 0u << 0u;
    }

    void requestOutsideThePoolIsNaked()
    {
        QFETCH(quint32, requested);
        QFETCH(quint32, ciaddr);
        Network network;
        QCOMPARE(network.exchange({.type = Request, .clientMac = A, .ciaddr = ciaddr, .requestedIp = requested}).type(), Nak);
        QCOMPARE(network.server.leaseIpForMac(A), 0u);
    }

    void renewalUsesTheClientAddress()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        const Reply ack = network.exchange({.type = Request, .clientMac = A, .ciaddr = First});
        QCOMPARE(ack.type(), Ack);
        QCOMPARE(ack.yiaddr, First);
        QCOMPARE(ack.udp.dstMac, A);
        QCOMPARE(ack.udp.dstIp, First);
    }

    void requestMovesTheLease()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        const Reply ack = network.exchange({.type = Request, .clientMac = A, .requestedIp = First + 6});
        QCOMPARE(ack.type(), Ack);
        QCOMPARE(ack.yiaddr, First + 6);
        QCOMPARE(network.server.leaseIpForMac(A), First + 6);
        QCOMPARE(network.lease(B), First);
    }

    void releaseFreesTheAddress()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        QVERIFY(network.deliver(dhcpFrame({.type = Release, .clientMac = A, .ciaddr = First})).isEmpty());
        QCOMPARE(network.server.leaseIpForMac(A), 0u);
        QCOMPARE(network.lease(B), First);
    }

    void releaseOfAnotherAddressIsIgnored()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        QCOMPARE(network.lease(B), First + 1);
        network.deliver(dhcpFrame({.type = Release, .clientMac = A, .ciaddr = First + 1}));
        QCOMPARE(network.server.leaseIpForMac(A), First);
        QCOMPARE(network.server.leaseIpForMac(B), First + 1);
    }

    void declinedAddressIsHeldBack()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        QVERIFY(network.deliver(dhcpFrame({.type = Decline, .clientMac = A, .requestedIp = First})).isEmpty());
        QCOMPARE(network.server.leaseIpForMac(A), 0u);
        QCOMPARE(network.lease(A), First + 1);
        QCOMPARE(network.lease(B, First), First + 2);
        QCOMPARE(network.exchange({.type = Request, .clientMac = C, .requestedIp = First}).type(), Nak);
    }

    void declineOfAnotherAddressIsIgnored()
    {
        Network network;
        QCOMPARE(network.lease(A), First);
        network.deliver(dhcpFrame({.type = Decline, .clientMac = B, .requestedIp = First}));
        network.deliver(dhcpFrame({.type = Decline, .clientMac = B, .requestedIp = First + 5}));
        QCOMPARE(network.server.leaseIpForMac(A), First);
        QCOMPARE(network.lease(B, First + 5), First + 5);
    }

    void clientAddressMustBeTheSender()
    {
        Network network;
        QByteArray frame = dhcpFrame({.type = Discover, .clientMac = B});
        frame.replace(6, 6, A); // sent by A on behalf of B
        QVERIFY(network.deliver(frame).isEmpty());
        QCOMPARE(network.server.leaseIpForMac(A), 0u);
        QCOMPARE(network.server.leaseIpForMac(B), 0u);
    }

    void malformedMessagesAreIgnored_data()
    {
        QTest::addColumn<QByteArray>("frame");
        const QByteArray valid = discover();
        const auto patched = [&](qsizetype at, const QByteArray &bytes) {
            QByteArray frame = valid;
            frame.replace(at, bytes.size(), bytes);
            return frame;
        };

        QTest::newRow("ARP ethertype") << patched(12, QByteArray::fromHex("0806"));
        QTest::newRow("IPv6 ethertype") << patched(12, QByteArray::fromHex("86dd"));
        QTest::newRow("TCP") << patched(14 + 9, QByteArray::fromHex("06"));
        QTest::newRow("header length 16") << patched(14, QByteArray::fromHex("44"));
        QTest::newRow("header length 60") << patched(14, QByteArray::fromHex("4f"));
        QTest::newRow("to the client port") << patched(34, QByteArray::fromHex("00430044"));
        QTest::newRow("other source port") << patched(34, QByteArray::fromHex("0045"));
        QTest::newRow("BOOTREPLY") << patched(BootpAt, QByteArray::fromHex("02"));
        QTest::newRow("token ring") << patched(BootpAt + 1, QByteArray::fromHex("06"));
        QTest::newRow("8-byte hardware address") << patched(BootpAt + 2, QByteArray::fromHex("08"));
        QTest::newRow("no magic cookie") << patched(BootpAt + 236, QByteArray(4, 0));
        QTest::newRow("shorter than BOOTP") << fromBootp(valid.mid(BootpAt, 239));
        QTest::newRow("no options") << withOptions({});
        QTest::newRow("type with two bytes") << withOptions(QByteArray::fromHex("35020101ff"));
        QTest::newRow("type past the end") << withOptions(QByteArray::fromHex("3501"));
        QTest::newRow("unknown type") << withOptions(QByteArray::fromHex("350109ff"));
        QTest::newRow("type after the end option") << withOptions(QByteArray::fromHex("ff350101"));
        QTest::newRow("type after an overlong option") << withOptions(QByteArray::fromHex("0cff350101ff"));
        QTest::newRow("only padding") << withOptions(QByteArray(64, 0));
    }

    void malformedMessagesAreIgnored()
    {
        QFETCH(QByteArray, frame);
        Network network;
        QVERIFY(network.deliver(frame).isEmpty());
        QCOMPARE(network.server.leaseIpForMac(A), 0u);
    }

    void inconsistentHeadersAreIgnored_data()
    {
        QTest::addColumn<qsizetype>("offset");
        QTest::addColumn<quint16>("value");
        const qsizetype size = discover().size();
        const quint16 ipLength = quint16(size - 14);
        const quint16 udpLength = quint16(size - 14 - 20);
        QTest::newRow("IPv6 version") << qsizetype(14) << quint16(0x6500);
        QTest::newRow("IP length past the frame") << qsizetype(16) << quint16(ipLength + 1);
        QTest::newRow("IP length below the headers") << qsizetype(16) << quint16(20 + 8 + 239);
        QTest::newRow("more fragments") << qsizetype(20) << quint16(0x2000);
        QTest::newRow("fragment offset") << qsizetype(20) << quint16(0x0001);
        QTest::newRow("UDP length past the packet") << qsizetype(38) << quint16(udpLength + 1);
        QTest::newRow("UDP length below the headers") << qsizetype(38) << quint16(8 + 239);
        QTest::newRow("UDP length cuts the message type") << qsizetype(38) << quint16(udpLength - 2);
    }

    void inconsistentHeadersAreIgnored()
    {
        QFETCH(qsizetype, offset);
        QFETCH(quint16, value);
        Network network;
        QByteArray frame = discover();
        set16(frame, offset, value);
        QVERIFY(network.deliver(frame).isEmpty());
        QCOMPARE(network.server.leaseIpForMac(A), 0u);
    }

    void optionsEndWithTheDatagram()
    {
        // A message type only in bytes after the datagram, as padding.
        Network network;
        const QByteArray frame = withOptions(QByteArray::fromHex("00")) + QByteArray::fromHex("350101ff");
        QVERIFY(network.deliver(frame).isEmpty());
    }

    void paddingIsAccepted()
    {
        Network network;
        QCOMPARE(network.deliver(discover() + QByteArray(16, 0)).size(), 1);
    }

    void dontFragmentIsAccepted()
    {
        // Linux sets it on UDP.
        Network network;
        QByteArray frame = discover();
        set16(frame, 20, 0x4000);
        QCOMPARE(network.deliver(frame).size(), 1);
    }

    void padAndUnknownOptionsAreSkipped()
    {
        Network network;
        // Pad, host name "abc", an empty option 12 and a requested address
        // of the wrong length, then the message type.
        const QByteArray frame = withOptions(QByteArray::fromHex("00000c036162630c0032030a0002350101ff"));
        QCOMPARE(network.deliver(frame).size(), 1);
        const Reply reply = parseReply(network.sent.constFirst());
        QCOMPARE(reply.type(), Offer);
        QCOMPARE(reply.yiaddr, First);
    }

    void everyTruncationIsSafe()
    {
        Network network;
        const QByteArray frame = dhcpFrame({.type = Request, .clientMac = A, .requestedIp = First, .extraOptions = QByteArray::fromHex("0c0461626364")});
        for (qsizetype size = 0; size < frame.size(); ++size) {
            for (const QByteArray &reply : network.deliver(frame.first(size)))
                QVERIFY(parseReply(reply).udp.valid);
        }
        // Also with lengths that state the cut.
        const QByteArray bootp = frame.mid(BootpAt);
        for (qsizetype size = 0; size < bootp.size(); ++size) {
            for (const QByteArray &reply : network.deliver(fromBootp(bootp.first(size))))
                QVERIFY(parseReply(reply).udp.valid);
        }
    }

    void randomOptionsAreSafe()
    {
        Network network;
        QRandomGenerator random(20261216);
        // Mostly bytes that make up valid options, so that some parse.
        const QByteArray common = QByteArray::fromHex("00010203040506070a3235ff");
        for (int i = 0; i < 5000; ++i) {
            QByteArray options;
            const int length = int(random.bounded(80));
            for (int j = 0; j < length; ++j)
                options.append(random.bounded(4) ? common.at(random.bounded(common.size())) : char(random.bounded(256)));
            for (const QByteArray &reply : network.deliver(withOptions(options))) {
                const Reply parsed = parseReply(reply);
                QVERIFY(parsed.udp.valid);
                QVERIFY(parsed.type() == Offer || parsed.type() == Ack || parsed.type() == Nak);
            }
        }
    }

    void arpForTheServerIsAnswered()
    {
        Network network;
        const QList<QByteArray> replies = network.deliver(arpRequest(A, First, ServerIp));
        QCOMPARE(replies.size(), 1);
        const QByteArray &reply = replies.constFirst();
        QCOMPARE(reply.size(), 14 + 28);
        QCOMPARE(reply.first(6), A);
        QCOMPARE(reply.mid(6, 6), ServerMac);
        QCOMPARE(get16(reply, 12), 0x0806);
        QCOMPARE(get16(reply, 20), 2);
        QCOMPARE(reply.mid(22, 6), ServerMac);
        QCOMPARE(get32(reply, 28), ServerIp);
        QCOMPARE(reply.mid(32, 6), A);
        QCOMPARE(get32(reply, 38), First);
    }

    void otherArpIsIgnored()
    {
        Network network;
        QVERIFY(network.deliver(arpRequest(A, First, Gateway)).isEmpty());
        QVERIFY(network.deliver(arpFrame(2, A, First, ServerIp)).isEmpty());
        QVERIFY(network.deliver(arpRequest(A, First, ServerIp).first(41)).isEmpty());
    }

    void withoutOwnAddressTheGatewayServes()
    {
        DhcpServer server(ServerMac);
        QList<QByteArray> sent;
        connect(&server, &VirtualSwitchPort::frameReady, this, [&](const QByteArray &frame) {
            sent.append(frame);
        });
        server.configure(Gateway, 0, 24, First, Last, 0);
        server.receiveFrame(arpRequest(A, First, Gateway));
        QVERIFY(sent.isEmpty());

        server.receiveFrame(discover());
        QCOMPARE(sent.size(), 1);
        const Reply offer = parseReply(sent.constFirst());
        QCOMPARE(offer.option32(54), Gateway);
        QCOMPARE(offer.udp.srcIp, Gateway);
        QVERIFY(!offer.options.contains(6));
    }

    void searchDomainIsAdvertised()
    {
        Network network;
        network.server.setSearchDomain(u"test-net.internal"_s);
        const Reply offer = network.exchange({.type = Discover, .clientMac = A});
        QCOMPARE(offer.options.value(15), "test-net.internal");
        QCOMPARE(offer.options.value(119), QByteArray("\x08test-net\x08internal\x00", 19));
    }

    void invalidSearchDomainsAreOmitted_data()
    {
        QTest::addColumn<QString>("domain");
        QTest::newRow("empty") << QString();
        QTest::newRow("empty label") << u"test..internal"_s;
        QTest::newRow("leading dot") << u".internal"_s;
        QTest::newRow("trailing dot") << u"internal."_s;
        QTest::newRow("label of 64") << QString(64, u'a') + u".internal"_s;
        QTest::newRow("201 characters") << QString(50, u'a') + u'.' + QString(50, u'b') + u'.' + QString(50, u'c') + u'.' + QString(48, u'd');
    }

    void invalidSearchDomainsAreOmitted()
    {
        QFETCH(QString, domain);
        Network network;
        network.server.setSearchDomain(u"test-net.internal"_s);
        network.server.setSearchDomain(domain);
        const Reply offer = network.exchange({.type = Discover, .clientMac = A});
        QCOMPARE(offer.type(), Offer);
        QVERIFY(!offer.options.contains(15));
        QVERIFY(!offer.options.contains(119));
    }

    void netmaskFollowsThePrefix_data()
    {
        QTest::addColumn<int>("prefix");
        QTest::addColumn<quint32>("netmask");
        QTest::newRow("16") << 16 << ipv4(255, 255, 0, 0);
        QTest::newRow("30") << 30 << ipv4(255, 255, 255, 252);
        QTest::newRow("32") << 32 << 0xffffffffu;
        QTest::newRow("0 falls back") << 0 << ipv4(255, 255, 255, 0);
        QTest::newRow("33 falls back") << 33 << ipv4(255, 255, 255, 0);
    }

    void netmaskFollowsThePrefix()
    {
        QFETCH(int, prefix);
        QFETCH(quint32, netmask);
        DhcpServer server(ServerMac);
        QList<QByteArray> sent;
        connect(&server, &VirtualSwitchPort::frameReady, this, [&](const QByteArray &frame) {
            sent.append(frame);
        });
        server.configure(Gateway, ServerIp, prefix, First, Last, DnsIp);
        server.receiveFrame(discover());
        QCOMPARE(sent.size(), 1);
        QCOMPARE(parseReply(sent.constFirst()).option32(1), netmask);
    }
};

QTEST_GUILESS_MAIN(DhcpServerTest)

#include "dhcpservertest.moc"
