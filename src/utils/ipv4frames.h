/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QtEndian>

#include <optional>

/// Ethernet frames with ARP and IPv4, as the services of a virtual network
/// receive and send them. Addresses are in host byte order.
namespace Ipv4Frames
{

/// The caller has checked that the number lies within @p data.
inline quint16 get16(QByteArrayView data, qsizetype offset)
{
    return qFromBigEndian<quint16>(data.data() + offset);
}

inline quint32 get32(QByteArrayView data, qsizetype offset)
{
    return qFromBigEndian<quint32>(data.data() + offset);
}

void put16(QByteArray &buffer, quint16 value);
void put32(QByteArray &buffer, quint32 value);

/// Internet checksum (RFC 1071).
[[nodiscard]] quint16 checksum(QByteArrayView data);

/// Answers an ARP request for @p ip with @p mac. Empty if @p frame is none.
[[nodiscard]] QByteArray arpReply(const QByteArray &frame, const QByteArray &mac, quint32 ip);

/// An IPv4 packet within a frame, without the padding of short frames.
struct Packet {
    QByteArrayView bytes;
    qsizetype headerSize = 0;
    quint8 protocol = 0;
    quint32 srcIp = 0;
    quint32 dstIp = 0;
};

/// Nothing if the header is inconsistent, or for a fragment: it holds only
/// part of a message, and there is no reassembly.
[[nodiscard]] std::optional<Packet> ipv4Packet(QByteArrayView frame);

struct Datagram {
    QByteArrayView dstMac;
    QByteArrayView srcMac;
    quint32 srcIp = 0;
    quint32 dstIp = 0;
    quint16 srcPort = 0;
    quint16 dstPort = 0;
    QByteArrayView payload;
};

/// The UDP datagram in @p frame, which the result points into.
[[nodiscard]] std::optional<Datagram> udpDatagram(QByteArrayView frame);
[[nodiscard]] QByteArray udpFrame(const Datagram &datagram);

}
