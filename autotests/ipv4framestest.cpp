/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>

#include "netframes.h"
#include "utils/ipv4frames.h"

using namespace NetFrames;

class Ipv4FramesTest : public QObject
{
    Q_OBJECT

private:
    const QByteArray m_guest = mac("525400000001");
    const QByteArray m_service = mac("02fa00000001");
    static constexpr quint32 GuestIp = ipv4(10, 0, 2, 100);
    static constexpr quint32 ServiceIp = ipv4(10, 0, 2, 1);

private Q_SLOTS:
    void checksums()
    {
        // The example of RFC 1071, and with half a word more.
        QCOMPARE(Ipv4Frames::checksum(QByteArray::fromHex("0001f203f4f5f6f7")), quint16(~0xddf2));
        QCOMPARE(Ipv4Frames::checksum(QByteArray::fromHex("0001f203f4f5f6f701")), quint16(~0xdef2));
    }

    void arpReplyGoesToTheRequester()
    {
        QByteArray request = arpRequest(m_guest, GuestIp, ServiceIp);
        QByteArray reply = Ipv4Frames::arpReply(request, m_service, ServiceIp);
        QCOMPARE(reply, m_guest + arpFrame(2, m_service, ServiceIp, GuestIp).mid(6).replace(26, 6, m_guest));

        // The address it asks for, not that of the frame (RFC 826).
        const QByteArray other = mac("525400000002");
        request.replace(22, 6, other);
        reply = Ipv4Frames::arpReply(request, m_service, ServiceIp);
        QCOMPARE(reply.first(6), m_guest);
        QCOMPARE(reply.mid(32, 6), other);
    }

    void arpForOtherAddressTypesIsIgnored_data()
    {
        QTest::addColumn<int>("offset");
        QTest::newRow("hardware type") << 15;
        QTest::newRow("protocol type") << 17;
        QTest::newRow("hardware size") << 18;
        QTest::newRow("protocol size") << 19;
    }

    void arpForOtherAddressTypesIsIgnored()
    {
        QFETCH(int, offset);
        QByteArray request = arpRequest(m_guest, GuestIp, ServiceIp);
        request[offset] = char(request[offset] + 1);
        QVERIFY(Ipv4Frames::arpReply(request, m_service, ServiceIp).isEmpty());
    }

    void datagramsSurviveTheRoundTrip()
    {
        const QByteArray frame = Ipv4Frames::udpFrame({m_guest, m_service, ServiceIp, GuestIp, 53, 4711, "payload"});
        QCOMPARE(frame, udpFrame(m_service, m_guest, ServiceIp, GuestIp, 53, 4711, "payload"));

        const auto datagram = Ipv4Frames::udpDatagram(frame);
        QVERIFY(datagram);
        QCOMPARE(datagram->dstMac, m_guest);
        QCOMPARE(datagram->srcMac, m_service);
        QCOMPARE(datagram->srcIp, ServiceIp);
        QCOMPARE(datagram->dstIp, GuestIp);
        QCOMPARE(datagram->srcPort, 53);
        QCOMPARE(datagram->dstPort, 4711);
        QCOMPARE(datagram->payload, "payload");
    }

    void headerSize()
    {
        QByteArray frame = udpFrame(m_guest, m_service, GuestIp, ServiceIp, 4711, 53, "payload");
        frame[14] = char(0x44); // less than the fixed part
        QVERIFY(!Ipv4Frames::ipv4Packet(frame));

        frame[14] = char(0x46); // one option
        frame.insert(34, QByteArray(4, char(1)));
        set16(frame, 16, get16(frame, 16) + 4);
        const auto packet = Ipv4Frames::ipv4Packet(frame);
        QVERIFY(packet);
        QCOMPARE(packet->headerSize, 24);
        QCOMPARE(Ipv4Frames::udpDatagram(frame)->payload, "payload");
    }
};

QTEST_GUILESS_MAIN(Ipv4FramesTest)

#include "ipv4framestest.moc"
