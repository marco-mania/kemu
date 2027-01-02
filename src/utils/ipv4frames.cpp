/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ipv4frames.h"

namespace
{
constexpr quint16 kEtherTypeIpv4 = 0x0800;
constexpr quint16 kEtherTypeArp = 0x0806;
constexpr quint8 kIpProtoUdp = 17;

constexpr qsizetype kEthernetSize = 14;
constexpr qsizetype kArpSize = 28;
constexpr qsizetype kIpv4Size = 20; // without options
constexpr qsizetype kUdpSize = 8;
}

void Ipv4Frames::put16(QByteArray &buffer, quint16 value)
{
    char bytes[2];
    qToBigEndian(value, bytes);
    buffer.append(bytes, 2);
}

void Ipv4Frames::put32(QByteArray &buffer, quint32 value)
{
    char bytes[4];
    qToBigEndian(value, bytes);
    buffer.append(bytes, 4);
}

quint16 Ipv4Frames::checksum(QByteArrayView data)
{
    quint32 sum = 0;
    for (qsizetype i = 0; i + 1 < data.size(); i += 2)
        sum += get16(data, i);
    if (data.size() & 1)
        sum += static_cast<quint32>(static_cast<quint8>(data.back())) << 8;
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return static_cast<quint16>(~sum);
}

QByteArray Ipv4Frames::arpReply(const QByteArray &frame, const QByteArray &mac, quint32 ip)
{
    if (frame.size() < kEthernetSize + kArpSize || get16(frame, 12) != kEtherTypeArp)
        return {};

    const QByteArrayView arp = QByteArrayView(frame).sliced(kEthernetSize, kArpSize);
    if (get16(arp, 0) != 1 || get16(arp, 2) != kEtherTypeIpv4 || arp[4] != 6 || arp[5] != 4) // Ethernet and IPv4
        return {};
    if (get16(arp, 6) != 1 || get32(arp, 24) != ip) // request for us?
        return {};

    QByteArray reply;
    reply.append(frame.sliced(6, 6)); // dst = requester
    reply.append(mac);
    put16(reply, kEtherTypeArp);
    reply.append(arp.first(6)); // address types and sizes
    put16(reply, 2); // reply
    reply.append(mac);
    put32(reply, ip);
    reply.append(arp.sliced(8, 10)); // the requester's MAC and IP
    return reply;
}

std::optional<Ipv4Frames::Packet> Ipv4Frames::ipv4Packet(QByteArrayView frame)
{
    if (frame.size() < kEthernetSize + kIpv4Size || get16(frame, 12) != kEtherTypeIpv4)
        return {};

    const QByteArrayView ip = frame.sliced(kEthernetSize);
    const qsizetype headerSize = (ip[0] & 0x0f) * 4;
    const qsizetype size = get16(ip, 2);
    if ((static_cast<quint8>(ip[0]) >> 4) != 4 || headerSize < kIpv4Size || size < headerSize || size > ip.size())
        return {};
    if (get16(ip, 6) & 0x3fff) // more fragments, or an offset
        return {};

    return Packet{
        .bytes = ip.first(size),
        .headerSize = headerSize,
        .protocol = static_cast<quint8>(ip[9]),
        .srcIp = get32(ip, 12),
        .dstIp = get32(ip, 16),
    };
}

std::optional<Ipv4Frames::Datagram> Ipv4Frames::udpDatagram(QByteArrayView frame)
{
    const auto ip = ipv4Packet(frame);
    if (!ip || ip->protocol != kIpProtoUdp)
        return {};

    const QByteArrayView udp = ip->bytes.sliced(ip->headerSize);
    if (udp.size() < kUdpSize)
        return {};
    const qsizetype size = get16(udp, 4);
    if (size < kUdpSize || size > udp.size())
        return {};

    return Datagram{
        .dstMac = frame.first(6),
        .srcMac = frame.sliced(6, 6),
        .srcIp = ip->srcIp,
        .dstIp = ip->dstIp,
        .srcPort = get16(udp, 0),
        .dstPort = get16(udp, 2),
        .payload = udp.sliced(kUdpSize, size - kUdpSize),
    };
}

QByteArray Ipv4Frames::udpFrame(const Datagram &datagram)
{
    const qsizetype udpSize = kUdpSize + datagram.payload.size();

    QByteArray ip;
    ip.append(char(0x45)); // version 4, IHL 5
    ip.append(char(0)); // DSCP/ECN
    put16(ip, static_cast<quint16>(kIpv4Size + udpSize));
    put16(ip, 0); // identification
    put16(ip, 0); // flags/fragment offset
    ip.append(char(64)); // TTL
    ip.append(char(kIpProtoUdp));
    put16(ip, 0); // checksum placeholder
    put32(ip, datagram.srcIp);
    put32(ip, datagram.dstIp);
    qToBigEndian(checksum(ip), ip.data() + 10);

    QByteArray frame;
    frame.append(datagram.dstMac);
    frame.append(datagram.srcMac);
    put16(frame, kEtherTypeIpv4);
    frame.append(ip);
    put16(frame, datagram.srcPort);
    put16(frame, datagram.dstPort);
    put16(frame, static_cast<quint16>(udpSize));
    put16(frame, 0); // no checksum: optional for IPv4
    frame.append(datagram.payload);
    return frame;
}
