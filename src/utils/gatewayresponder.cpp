/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "gatewayresponder.h"

#include <QHostAddress>
#include <QtEndian>

#include "utils/ipv4frames.h"

#include "kemu_debug.h"

using namespace Ipv4Frames;

namespace
{

constexpr quint8 kIpProtoIcmp = 1;

} // namespace

GatewayResponder::GatewayResponder(const QByteArray &mac, quint32 gatewayIp, QObject *parent)
    : VirtualSwitchPort(parent)
    , m_mac(mac)
    , m_gatewayIp(gatewayIp)
{
}

void GatewayResponder::receiveFrame(const QByteArray &frame)
{
    const QByteArray reply = arpReply(frame, m_mac, m_gatewayIp);
    if (reply.isEmpty()) {
        answerIcmpEcho(frame);
        return;
    }
    qCDebug(KEMU) << "GatewayResponder: answering ARP for" << QHostAddress(m_gatewayIp).toString() << "to" << reply.first(6).toHex(':');
    Q_EMIT frameReady(reply);
}

void GatewayResponder::answerIcmpEcho(const QByteArray &frame)
{
    const auto ip = ipv4Packet(frame);
    if (!ip || ip->protocol != kIpProtoIcmp || ip->dstIp != m_gatewayIp || ip->bytes.size() < ip->headerSize + 8)
        return;
    if (ip->bytes[ip->headerSize] != 8) // echo request
        return;

    qCDebug(KEMU) << "GatewayResponder: answering ICMP echo to" << QHostAddress(m_gatewayIp).toString() << "from" << QHostAddress(ip->srcIp).toString();

    QByteArray header = ip->bytes.first(ip->headerSize).toByteArray();
    qToBigEndian<quint16>(0, header.data() + 10);
    qToBigEndian(m_gatewayIp, header.data() + 12);
    qToBigEndian(ip->srcIp, header.data() + 16);
    qToBigEndian(checksum(header), header.data() + 10);

    QByteArray icmp = ip->bytes.sliced(ip->headerSize).toByteArray();
    icmp[0] = 0; // echo reply
    qToBigEndian<quint16>(0, icmp.data() + 2);
    qToBigEndian(checksum(icmp), icmp.data() + 2);

    QByteArray reply;
    reply.append(frame.sliced(6, 6)); // dst MAC = sender MAC
    reply.append(m_mac);
    reply.append(frame.sliced(12, 2)); // EtherType IPv4
    reply.append(header);
    reply.append(icmp);
    Q_EMIT frameReady(reply);
}
