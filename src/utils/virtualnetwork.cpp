/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "virtualnetwork.h"

#include <QHostAddress>

std::optional<VirtualNetwork::PortForward> VirtualNetwork::PortForward::fromString(const QString &entry)
{
    const qsizetype slash = entry.indexOf(u'/');
    if (slash < 0)
        return std::nullopt;

    const QString protocol = entry.left(slash).toLower();
    const QStringList parts = entry.mid(slash + 1).split(u':');
    if ((protocol != u"tcp"_s && protocol != u"udp"_s) || parts.size() != 3)
        return std::nullopt;

    // 0 if it is not a number a port can have.
    const quint16 hostPort = parts.at(0).toUShort();
    const quint16 guestPort = parts.at(2).toUShort();
    const QHostAddress guestAddress(parts.at(1));
    if (hostPort == 0 || guestPort == 0 || guestAddress.protocol() != QAbstractSocket::IPv4Protocol)
        return std::nullopt;
    return PortForward{protocol == u"udp"_s, hostPort, guestAddress.toIPv4Address(), guestPort};
}
