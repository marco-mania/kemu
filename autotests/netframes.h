/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

// Ethernet, ARP, IPv4 and UDP frames for the DHCP and DNS server tests.

#include <QByteArray>
#include <QtEndian>

namespace NetFrames
{

inline QByteArray mac(const char *hex)
{
    return QByteArray::fromHex(hex);
}

constexpr quint32 ipv4(quint32 a, quint32 b, quint32 c, quint32 d)
{
    return (a << 24) | (b << 16) | (c << 8) | d;
}

inline const QByteArray BroadcastMac = QByteArray(6, char(0xff));

inline void put16(QByteArray &buffer, quint16 value)
{
    char bytes[2];
    qToBigEndian(value, bytes);
    buffer.append(bytes, 2);
}

inline void put32(QByteArray &buffer, quint32 value)
{
    char bytes[4];
    qToBigEndian(value, bytes);
    buffer.append(bytes, 4);
}

inline quint16 get16(const QByteArray &buffer, qsizetype offset)
{
    return qFromBigEndian<quint16>(buffer.constData() + offset);
}

inline quint32 get32(const QByteArray &buffer, qsizetype offset)
{
    return qFromBigEndian<quint32>(buffer.constData() + offset);
}

inline void set16(QByteArray &buffer, qsizetype offset, quint16 value)
{
    qToBigEndian(value, buffer.data() + offset);
}

inline quint16 ipChecksum(const QByteArray &header)
{
    quint32 sum = 0;
    for (qsizetype i = 0; i + 1 < header.size(); i += 2)
        sum += get16(header, i);
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return quint16(~sum);
}

/// Ethernet, IPv4 without options and UDP without checksum.
inline QByteArray udpFrame(const QByteArray &srcMac,
                           const QByteArray &dstMac,
                           quint32 srcIp,
                           quint32 dstIp,
                           quint16 srcPort,
                           quint16 dstPort,
                           const QByteArray &payload,
                           quint8 protocol = 17)
{
    QByteArray ip;
    ip.append(char(0x45)).append(char(0));
    put16(ip, quint16(20 + 8 + payload.size()));
    put32(ip, 0); // identification, flags, fragment offset
    ip.append(char(64)).append(char(protocol));
    put16(ip, 0);
    put32(ip, srcIp);
    put32(ip, dstIp);
    set16(ip, 10, ipChecksum(ip));

    QByteArray frame = dstMac + srcMac;
    put16(frame, 0x0800);
    frame += ip;
    put16(frame, srcPort);
    put16(frame, dstPort);
    put16(frame, quint16(8 + payload.size()));
    put16(frame, 0);
    return frame + payload;
}

inline QByteArray arpFrame(quint16 operation, const QByteArray &srcMac, quint32 srcIp, quint32 targetIp)
{
    QByteArray frame = BroadcastMac + srcMac;
    put16(frame, 0x0806);
    put16(frame, 1);
    put16(frame, 0x0800);
    frame.append(char(6)).append(char(4));
    put16(frame, operation);
    frame += srcMac;
    put32(frame, srcIp);
    frame += QByteArray(6, 0);
    put32(frame, targetIp);
    return frame;
}

inline QByteArray arpRequest(const QByteArray &srcMac, quint32 srcIp, quint32 targetIp)
{
    return arpFrame(1, srcMac, srcIp, targetIp);
}

/// A UDP datagram taken apart, valid only if its headers are consistent.
struct Udp {
    bool valid = false;
    QByteArray dstMac;
    QByteArray srcMac;
    quint32 srcIp = 0;
    quint32 dstIp = 0;
    quint16 srcPort = 0;
    quint16 dstPort = 0;
    QByteArray payload;
};

inline Udp parseUdp(const QByteArray &frame)
{
    Udp udp;
    if (frame.size() < 14 + 20 + 8 || get16(frame, 12) != 0x0800)
        return udp;
    const QByteArray ip = frame.mid(14, 20);
    if (quint8(ip[0]) != 0x45 || quint8(ip[9]) != 17 || ipChecksum(ip) != 0)
        return udp;
    if (get16(ip, 2) != frame.size() - 14 || get16(frame, 38) != frame.size() - 34)
        return udp;
    udp.valid = true;
    udp.dstMac = frame.first(6);
    udp.srcMac = frame.mid(6, 6);
    udp.srcIp = get32(ip, 12);
    udp.dstIp = get32(ip, 16);
    udp.srcPort = get16(frame, 34);
    udp.dstPort = get16(frame, 36);
    udp.payload = frame.mid(42);
    return udp;
}

struct DhcpMessage {
    quint8 type = 1;
    QByteArray clientMac = {};
    quint32 xid = 0x2a2a2a2a;
    quint16 flags = 0;
    quint32 ciaddr = 0;
    quint32 requestedIp = 0;
    QByteArray extraOptions = {};
};

/// A client's DHCP message, sent from its MAC.
inline QByteArray dhcpFrame(const DhcpMessage &message)
{
    QByteArray bootp;
    bootp.append(char(1)).append(char(1)).append(char(6)).append(char(0));
    put32(bootp, message.xid);
    put16(bootp, 0);
    put16(bootp, message.flags);
    put32(bootp, message.ciaddr);
    put32(bootp, 0);
    put32(bootp, 0);
    put32(bootp, 0);
    bootp += message.clientMac + QByteArray(10, 0);
    bootp += QByteArray(64 + 128, 0);
    put32(bootp, 0x63825363);
    bootp.append(char(53)).append(char(1)).append(char(message.type));
    if (message.requestedIp != 0) {
        bootp.append(char(50)).append(char(4));
        put32(bootp, message.requestedIp);
    }
    bootp += message.extraOptions;
    bootp.append(char(255));
    return udpFrame(message.clientMac, BroadcastMac, message.ciaddr, 0xffffffffu, 68, 67, bootp);
}

} // namespace NetFrames
