/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

// The virtual network of the netstack target, for the target and its seeds:
// 10.0.2.0/24 with gateway, DHCP and DNS server, and four guests whose host
// names the DNS server knows. The input format is described in netstack.cpp.

#include <QByteArray>
#include <QString>

namespace NetFuzz
{
constexpr quint32 ipv4(quint32 a, quint32 b, quint32 c, quint32 d)
{
    return (a << 24) | (b << 16) | (c << 8) | d;
}

constexpr quint32 Gateway = ipv4(10, 0, 2, 1);
constexpr quint32 DhcpIp = ipv4(10, 0, 2, 2);
constexpr quint32 DnsIp = ipv4(10, 0, 2, 3);
constexpr quint32 PoolStart = ipv4(10, 0, 2, 100);
// The setup byte picks a pool of 1 to PoolSizes addresses.
constexpr int PoolSizes = 8;
// Setup bit: a network without DHCP, whose DNS server knows no addresses.
constexpr quint8 NoDhcp = 0x08;

inline const QString Zone = QStringLiteral("fuzz.internal");

inline const QByteArray GatewayMac = QByteArray::fromHex("02fa00000001");
inline const QByteArray DhcpMac = QByteArray::fromHex("02fa00000002");
inline const QByteArray DnsMac = QByteArray::fromHex("02fa00000003");

constexpr int GuestCount = 4;

inline QByteArray guestMac(int guest)
{
    return QByteArray::fromHex("5254000000") + char(guest + 1);
}

inline QString guestName(int guest)
{
    static const char *const names[GuestCount] = {"alpha", "beta", "gamma", "delta"};
    return QString::fromLatin1(names[guest]);
}
}
