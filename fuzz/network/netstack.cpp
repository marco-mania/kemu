/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// The services of a virtual network, gateway responder, DHCP server and DNS
// server, wired as VirtualSwitch connects them and fed with the frames of
// guests: bytes the host takes from VMs it cannot trust.
//
// Input: a setup byte (pool size and NoDhcp, see netfuzz.h), then records of
// a byte that picks the sending guest, two bytes of frame length
// (little-endian) and the frame. The switch passes only frames with the
// guest's own source MAC, so the target writes that MAC into each frame.
//
// Checks beyond crash safety: every frame a service sends comes from its
// MAC, goes to the frame's sender or to everyone, and has consistent
// headers, without fragments; a frame makes the services send a bounded number of frames; no
// address is leased to two guests, nor outside the pool.

#include <QLoggingCategory>
#include <QObject>

#include <memory>
#include <utility>

#include "fuzzinput.h"
#include "netfuzz.h"
#include "utils/dhcpserver.h"
#include "utils/dnsserver.h"
#include "utils/gatewayresponder.h"

using namespace NetFuzz;
using namespace Qt::StringLiterals;

namespace
{
// Far more than any request needs: a reply, and nothing in return.
constexpr int MaxSentPerFrame = 8;

const QByteArray Broadcast(6, char(0xff));

quint16 be16(const QByteArray &frame, qsizetype offset)
{
    return quint16(quint8(frame[offset]) << 8 | quint8(frame[offset + 1]));
}

quint16 checksum(const char *data, qsizetype length)
{
    quint32 sum = 0;
    for (qsizetype i = 0; i < length; i += 2)
        sum += quint32(quint8(data[i])) << 8 | (i + 1 < length ? quint8(data[i + 1]) : 0);
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return quint16(~sum);
}

/// A frame as the services build them: ARP, or IPv4 with UDP or ICMP.
void checkHeaders(const QByteArray &frame)
{
    const quint16 etherType = be16(frame, 12);
    FUZZ_CHECK(etherType == 0x0806 || etherType == 0x0800);
    if (etherType == 0x0806) {
        FUZZ_CHECK(frame.size() == 14 + 28);
        return;
    }

    FUZZ_CHECK(frame.size() >= 14 + 20);
    const char *ip = frame.constData() + 14;
    const int ihl = (ip[0] & 0x0f) * 4;
    FUZZ_CHECK(quint8(ip[0]) >> 4 == 4 && ihl >= 20 && frame.size() >= 14 + ihl);
    FUZZ_CHECK(be16(frame, 16) == frame.size() - 14);
    FUZZ_CHECK((be16(frame, 20) & 0x3fff) == 0); // no fragment
    FUZZ_CHECK(checksum(ip, ihl) == 0);

    const qsizetype payload = frame.size() - 14 - ihl;
    switch (quint8(ip[9])) {
    case 17:
        FUZZ_CHECK(payload >= 8 && be16(frame, 14 + ihl + 4) == payload);
        break;
    case 1:
        FUZZ_CHECK(payload >= 8 && checksum(ip + ihl, payload) == 0);
        break;
    default:
        fuzzCheckFailed("a service sent IPv4 other than UDP or ICMP", __FILE__, __LINE__);
    }
}

class Network
{
public:
    explicit Network(quint8 setup)
        : m_poolSize(1 + setup % PoolSizes)
    {
        m_gateway = std::make_unique<GatewayResponder>(GatewayMac, Gateway);
        m_ports.append({m_gateway.get(), GatewayMac});

        if (!(setup & NoDhcp)) {
            m_dhcp = std::make_unique<DhcpServer>(DhcpMac);
            m_dhcp->configure(Gateway, DhcpIp, 24, PoolStart, PoolStart + m_poolSize - 1, DnsIp, {DnsIp});
            m_dhcp->setSearchDomain(Zone);
            m_ports.append({m_dhcp.get(), DhcpMac});
        }

        m_dns = std::make_unique<DnsServer>(DnsMac);
        // Without upstream: forwarding would send to the host's resolver.
        m_dns->configure(DnsIp, Zone, false);
        m_dns->setDhcpServer(m_dhcp.get());
        for (int guest = 0; guest < GuestCount; ++guest)
            m_dns->addHost(guestName(guest), guestMac(guest));
        m_ports.append({m_dns.get(), DnsMac});

        for (const Port &port : std::as_const(m_ports)) {
            QObject::connect(port.service, &VirtualSwitchPort::frameReady, port.service, [this, port](const QByteArray &frame) {
                sent(port, frame);
            });
        }
    }

    void fromGuest(const QByteArray &frame)
    {
        m_sentForFrame = 0;
        deliver(frame, nullptr);
        checkLeases();
    }

private:
    struct Port {
        VirtualSwitchPort *service;
        QByteArray mac;
    };

    // VirtualSwitch::forwardFrame() for the services: broadcast and multicast
    // to all but the sender, unicast to the owner of the MAC.
    void deliver(const QByteArray &frame, const VirtualSwitchPort *from)
    {
        if (frame.size() < 14)
            return;
        const QByteArray previous = std::exchange(m_sender, frame.mid(6, 6));
        const bool everyone = frame[0] & 0x01;
        for (const Port &port : std::as_const(m_ports)) {
            if (port.service != from && (everyone || port.service->ownsMac(frame.first(6))))
                port.service->receiveFrame(frame);
        }
        m_sender = previous;
    }

    void sent(const Port &port, const QByteArray &frame)
    {
        FUZZ_CHECK(++m_sentForFrame <= MaxSentPerFrame);
        FUZZ_CHECK(frame.size() >= 14 && frame.mid(6, 6) == port.mac);
        FUZZ_CHECK(frame.first(6) == m_sender || frame.first(6) == Broadcast);
        checkHeaders(frame);
        deliver(frame, port.service);
    }

    void checkLeases() const
    {
        if (!m_dhcp)
            return;
        QList<quint32> leased;
        for (int guest = 0; guest < GuestCount; ++guest) {
            const quint32 ip = m_dhcp->leaseIpForMac(guestMac(guest));
            if (ip == 0)
                continue;
            FUZZ_CHECK(ip >= PoolStart && ip < PoolStart + quint32(m_poolSize));
            FUZZ_CHECK(!leased.contains(ip));
            leased << ip;
        }
    }

    const int m_poolSize;
    std::unique_ptr<GatewayResponder> m_gateway;
    std::unique_ptr<DhcpServer> m_dhcp;
    std::unique_ptr<DnsServer> m_dns;
    QList<Port> m_ports;
    QByteArray m_sender;
    int m_sentForFrame = 0;
};
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    // The services log every frame; that would slow the fuzzer down.
    static const bool quiet = [] {
        QLoggingCategory::setFilterRules(u"org.kde.kemu*=false"_s);
        return true;
    }();
    Q_UNUSED(quiet)

    FuzzInput input(data, size);
    Network network(input.byte());
    while (!input.atEnd()) {
        const int guest = input.byte() % GuestCount;
        QByteArray frame = input.take(input.u16()).toByteArray();
        // The switch needs the addresses to forward a frame.
        if (frame.size() < 14)
            continue;
        frame.replace(6, 6, guestMac(guest));
        network.fromGuest(frame);
    }
    return 0;
}
