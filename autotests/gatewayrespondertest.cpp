/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// The gateway of virtual networks without NAT: it answers ARP and ping for
// its address and nothing else.

#include <QTest>

#include "netframes.h"
#include "utils/gatewayresponder.h"

using namespace NetFrames;

namespace
{
constexpr quint32 Gateway = ipv4(10, 0, 2, 1);
constexpr quint32 GuestIp = ipv4(10, 0, 2, 100);
const QByteArray GatewayMac = mac("52540000ff01");
const QByteArray Guest = mac("525400000001");

/// An ICMP echo request from the guest to dstIp.
QByteArray ping(quint32 dstIp)
{
    QByteArray icmp;
    icmp.append(char(8)).append(char(0));
    put16(icmp, 0);
    put32(icmp, 0x12340001);
    icmp += "ping";
    set16(icmp, 2, ipChecksum(icmp));

    QByteArray frame = udpFrame(Guest, GatewayMac, GuestIp, dstIp, 0, 0, {}, 1);
    frame.chop(8); // no UDP header
    set16(frame, 16, quint16(20 + icmp.size()));
    set16(frame, 24, 0);
    set16(frame, 24, ipChecksum(frame.mid(14, 20)));
    return frame + icmp;
}
}

class GatewayResponderTest : public QObject
{
    Q_OBJECT

private:
    QList<QByteArray> deliver(const QByteArray &frame)
    {
        GatewayResponder gateway(GatewayMac, Gateway);
        QList<QByteArray> sent;
        connect(&gateway, &VirtualSwitchPort::frameReady, &gateway, [&sent](const QByteArray &reply) {
            sent << reply;
        });
        gateway.receiveFrame(frame);
        return sent;
    }

private Q_SLOTS:
    void arpForTheGateway()
    {
        const QList<QByteArray> sent = deliver(arpRequest(Guest, GuestIp, Gateway));
        QCOMPARE(sent.size(), 1);
        const QByteArray &reply = sent.constFirst();

        QCOMPARE(reply.size(), 14 + 28);
        QCOMPARE(reply.first(6), Guest);
        QCOMPARE(reply.mid(6, 6), GatewayMac);
        QCOMPARE(get16(reply, 12), 0x0806);
        QCOMPARE(get16(reply, 14), 1); // Ethernet
        QCOMPARE(get16(reply, 16), 0x0800);
        QCOMPARE(quint8(reply[18]), 6);
        QCOMPARE(quint8(reply[19]), 4);
        QCOMPARE(get16(reply, 20), 2); // reply
        QCOMPARE(reply.mid(22, 6), GatewayMac);
        QCOMPARE(get32(reply, 28), Gateway);
        QCOMPARE(reply.mid(32, 6), Guest);
        QCOMPARE(get32(reply, 38), GuestIp);
    }

    void arpForOthersIsIgnored()
    {
        QVERIFY(deliver(arpRequest(Guest, GuestIp, GuestIp + 1)).isEmpty());
        QVERIFY(deliver(arpFrame(2, Guest, GuestIp, Gateway)).isEmpty());
    }

    void pingToTheGateway()
    {
        const QByteArray request = ping(Gateway);
        const QList<QByteArray> sent = deliver(request);
        QCOMPARE(sent.size(), 1);
        const QByteArray &reply = sent.constFirst();

        QCOMPARE(reply.size(), request.size());
        QCOMPARE(reply.first(6), Guest);
        QCOMPARE(reply.mid(6, 6), GatewayMac);
        QCOMPARE(get32(reply, 26), Gateway);
        QCOMPARE(get32(reply, 30), GuestIp);
        QCOMPARE(ipChecksum(reply.mid(14, 20)), 0);
        QCOMPARE(quint8(reply[34]), 0); // echo reply
        QCOMPARE(ipChecksum(reply.mid(34)), 0);
        QCOMPARE(reply.mid(38), request.mid(38));
    }

    void pingToOthersIsIgnored()
    {
        QVERIFY(deliver(ping(GuestIp + 1)).isEmpty());
    }

    void pingThatIsNoWholeIpv4IsIgnored_data()
    {
        QTest::addColumn<qsizetype>("offset");
        QTest::addColumn<quint16>("value");
        QTest::newRow("IPv6 version") << qsizetype(14) << quint16(0x6500);
        QTest::newRow("more fragments") << qsizetype(20) << quint16(0x2000);
        QTest::newRow("fragment offset") << qsizetype(20) << quint16(0x0001);
    }

    void pingThatIsNoWholeIpv4IsIgnored()
    {
        QFETCH(qsizetype, offset);
        QFETCH(quint16, value);
        QByteArray request = ping(Gateway);
        set16(request, offset, value);
        set16(request, 24, 0);
        set16(request, 24, ipChecksum(request.mid(14, 20)));
        QVERIFY(deliver(request).isEmpty());
    }

    void dontFragmentIsAccepted()
    {
        QByteArray request = ping(Gateway);
        set16(request, 20, 0x4000);
        set16(request, 24, 0);
        set16(request, 24, ipChecksum(request.mid(14, 20)));
        QCOMPARE(deliver(request).size(), 1);
    }
};

QTEST_GUILESS_MAIN(GatewayResponderTest)

#include "gatewayrespondertest.moc"
