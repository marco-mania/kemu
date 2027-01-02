/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dnsserver.h"

#include <QFile>
#include <QHostAddress>
#include <QNetworkDatagram>
#include <QRandomGenerator>
#include <QStringList>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>

#include <algorithm>

#include "utils/dhcpserver.h"
#include "utils/ipv4frames.h"

#include "kemu_debug.h"

using namespace Ipv4Frames;
using namespace Qt::StringLiterals;

namespace
{

constexpr quint16 kDnsPort = 53;

constexpr quint16 kDnsTypeA = 1;
constexpr quint16 kDnsTypePtr = 12;
constexpr quint16 kDnsTypeAaaa = 28;
constexpr quint16 kDnsTypeOpt = 41;
constexpr quint16 kDnsTypeAny = 255;
constexpr quint16 kDnsClassIn = 1;
constexpr quint16 kDnsClassAny = 255;

constexpr quint32 kDefaultTtl = 30;
constexpr int kUpstreamTimeoutMs = 4000;
constexpr int kMaxPendingQueries = 512;
// A share for each guest, so that one cannot block the others.
constexpr int kMaxPendingPerClient = 128;

// Answers must fit into one Ethernet frame: no IP fragmentation here.
constexpr int kMaxUdpPayload = 1500 - 20 - 8;
constexpr quint16 kMaxEdnsPayload = 1232;

/// Parses the name of a question at offset into a dotted lowercase string;
/// endOffset receives the position right after it, where QTYPE begins.
/// Compression is refused: a question has nothing before it to point to, and
/// echoed in a response, a pointer past it would point into the answer.
bool parseQuestionName(QByteArrayView data, qsizetype offset, QString *name, qsizetype *endOffset)
{
    QStringList labels;
    qsizetype pos = offset;
    while (true) {
        if (pos >= data.size())
            return false;
        const quint8 len = static_cast<quint8>(data[pos++]);
        if (len == 0)
            break;
        if (len & 0xc0)
            return false; // compression pointer or reserved label type
        if (pos + len > data.size())
            return false;
        labels << QString::fromLatin1(data.sliced(pos, len)).toLower();
        pos += len;
    }

    *endOffset = pos;
    *name = labels.join(u'.');
    return true;
}

qsizetype skipDnsName(QByteArrayView data, qsizetype offset)
{
    while (offset < data.size()) {
        const quint8 len = static_cast<quint8>(data[offset]);
        if ((len & 0xc0) == 0xc0)
            return offset + 2 <= data.size() ? offset + 2 : -1;
        if (len & 0xc0)
            return -1;
        offset += 1 + len;
        if (len == 0)
            return offset;
    }
    return -1;
}

void clampEdnsPayloadSize(QByteArray &msg)
{
    if (msg.size() < 12)
        return;
    const QByteArrayView view(msg);
    const int answerRecords = get16(view, 6) + get16(view, 8);
    const int records = answerRecords + get16(view, 10);

    qsizetype offset = 12;
    for (int i = 0; i < get16(view, 4); ++i) {
        offset = skipDnsName(view, offset);
        if (offset < 0)
            return;
        offset += 4;
    }
    for (int i = 0; i < records; ++i) {
        offset = skipDnsName(view, offset);
        if (offset < 0 || offset + 10 > view.size())
            return;
        if (i >= answerRecords && get16(view, offset) == kDnsTypeOpt && get16(view, offset + 2) > kMaxEdnsPayload)
            qToBigEndian(kMaxEdnsPayload, msg.data() + offset + 2);
        offset += 10 + get16(view, offset + 8);
    }
}

void appendDnsName(QByteArray &buf, const QString &name)
{
    const QStringList labels = name.split(u'.');
    for (const QString &label : labels) {
        const QByteArray l = label.toLatin1();
        buf.append(char(l.size()));
        buf.append(l);
    }
    buf.append(char(0));
}

/// First IPv4 nameserver from /etc/resolv.conf, 0 if none.
quint32 firstUpstreamResolver()
{
    QFile file(u"/etc/resolv.conf"_s);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().trimmed();
        if (!line.startsWith("nameserver"))
            continue;
        const QHostAddress addr(QString::fromLatin1(line.mid(10).trimmed()));
        if (addr.protocol() == QAbstractSocket::IPv4Protocol)
            return addr.toIPv4Address();
    }
    return 0;
}

} // namespace

DnsServer::DnsServer(const QByteArray &serverMac, QObject *parent)
    : VirtualSwitchPort(parent)
    , m_serverMac(serverMac)
{
}

void DnsServer::configure(quint32 serverIp, const QString &zone, bool forwardUpstream)
{
    m_serverIp = serverIp;
    m_zone = zone.toLower();
    m_forwardUpstream = forwardUpstream;
    m_upstreamIp = forwardUpstream ? firstUpstreamResolver() : 0;
    m_upstreamPort = kDnsPort;
    openUpstream();

    qCDebug(KEMU) << "DnsServer: configured, address" << QHostAddress(m_serverIp).toString() << "zone" << m_zone << "upstream"
                  << (m_upstreamIp != 0 ? QHostAddress(m_upstreamIp).toString() : u"none"_s);
}

void DnsServer::setUpstreamResolver(quint32 ip, quint16 port)
{
    if (!m_forwardUpstream)
        return;
    m_upstreamIp = ip;
    m_upstreamPort = port;
    openUpstream();
}

void DnsServer::openUpstream()
{
    if (m_upstreamIp == 0 || m_upstream)
        return;
    m_upstream = new QUdpSocket(this);
    connect(m_upstream, &QUdpSocket::readyRead, this, &DnsServer::onUpstreamReadyRead);
}

void DnsServer::setDhcpServer(DhcpServer *dhcp)
{
    m_dhcp = dhcp;
}

void DnsServer::addHost(const QString &hostname, const QByteArray &mac)
{
    if (hostname.isEmpty() || mac.size() != 6)
        return;
    m_hostByMac.insert(mac, hostname.toLower());
    qCDebug(KEMU) << "DnsServer: registered host" << hostname.toLower() << "for" << mac.toHex(':');
}

void DnsServer::removeHost(const QByteArray &mac)
{
    m_hostByMac.remove(mac);
}

quint32 DnsServer::addressForHost(const QString &hostname) const
{
    if (!m_dhcp)
        return 0;
    for (auto it = m_hostByMac.constBegin(); it != m_hostByMac.constEnd(); ++it) {
        if (it.value() == hostname) {
            const quint32 ip = m_dhcp->leaseIpForMac(it.key());
            if (ip != 0)
                return ip;
        }
    }
    return 0;
}

QString DnsServer::hostForAddress(quint32 ip) const
{
    if (!m_dhcp)
        return {};
    for (auto it = m_hostByMac.constBegin(); it != m_hostByMac.constEnd(); ++it) {
        if (m_dhcp->leaseIpForMac(it.key()) == ip)
            return it.value() + u'.' + m_zone;
    }
    return {};
}

void DnsServer::receiveFrame(const QByteArray &frame)
{
    if (m_serverIp == 0)
        return;

    const QByteArray reply = arpReply(frame, m_serverMac, m_serverIp);
    if (!reply.isEmpty()) {
        Q_EMIT frameReady(reply);
        return;
    }

    const auto udp = udpDatagram(frame);
    if (!udp || udp->dstIp != m_serverIp || udp->dstPort != kDnsPort || udp->payload.size() < 12)
        return;

    handleQuery(udp->srcMac.toByteArray(), udp->srcIp, udp->srcPort, udp->payload);
}

void DnsServer::handleQuery(const QByteArray &clientMac, quint32 clientIp, quint16 clientPort, QByteArrayView dns)
{
    const quint16 flags = get16(dns, 2);
    if (flags & 0x8000) // not a query
        return;
    if (get16(dns, 4) != 1) // exactly one question
        return;

    QString qname;
    qsizetype questionEnd = 0;
    if (!parseQuestionName(dns, 12, &qname, &questionEnd) || questionEnd + 4 > dns.size())
        return;
    const quint16 qtype = get16(dns, questionEnd);
    const quint16 qclass = get16(dns, questionEnd + 2);

    qCDebug(KEMU) << "DnsServer: query" << qname << "type" << qtype << "from" << QHostAddress(clientIp).toString();

    // Response scaffold: header + echoed question section.
    const auto buildResponse = [&](quint16 rcode, bool authoritative, const QByteArray &answers, int answerCount) {
        QByteArray response = dns.first(questionEnd + 4).toByteArray();
        quint16 rflags = 0x8000 | (flags & 0x0100); // QR, preserve RD
        if (authoritative)
            rflags |= 0x0400;
        if (m_upstreamIp != 0)
            rflags |= 0x0080; // RA
        rflags |= rcode & 0x0f;
        qToBigEndian(rflags, response.data() + 2);
        qToBigEndian<quint16>(static_cast<quint16>(answerCount), response.data() + 6);
        qToBigEndian<quint16>(0, response.data() + 8); // NSCOUNT
        qToBigEndian<quint16>(0, response.data() + 10); // ARCOUNT (strip EDNS)
        response.append(answers);
        sendResponse(clientMac, clientIp, clientPort, response);
    };

    // PTR: reverse lookup into the lease table.
    if (qtype == kDnsTypePtr && qname.endsWith(u".in-addr.arpa"_s)) {
        const QStringList parts = qname.left(qname.size() - 13).split(u'.');
        if (parts.size() == 4) {
            quint32 addr = 0;
            bool ok = true;
            for (int i = 3; i >= 0; --i) {
                bool okPart = false;
                const uint part = parts.at(i).toUInt(&okPart);
                if (!okPart || part > 255) {
                    ok = false;
                    break;
                }
                addr = (addr << 8) | part;
            }
            if (ok) {
                const QString fqdn = hostForAddress(addr);
                if (!fqdn.isEmpty()) {
                    QByteArray answer;
                    put16(answer, 0xc00c); // name: pointer to the question
                    put16(answer, kDnsTypePtr);
                    put16(answer, kDnsClassIn);
                    put32(answer, kDefaultTtl);
                    QByteArray rdata;
                    appendDnsName(rdata, fqdn);
                    put16(answer, static_cast<quint16>(rdata.size()));
                    answer.append(rdata);
                    qCDebug(KEMU) << "DnsServer: PTR" << QHostAddress(addr).toString() << "->" << fqdn;
                    buildResponse(0, true, answer, 1);
                    return;
                }
            }
        }
        forwardQuery(clientMac, clientIp, clientPort, dns.toByteArray(), questionEnd);
        return;
    }

    if (qclass != kDnsClassIn && qclass != kDnsClassAny) {
        forwardQuery(clientMac, clientIp, clientPort, dns.toByteArray(), questionEnd);
        return;
    }

    // Local zone: "<label>.<zone>".
    const bool inZone = qname == m_zone || qname.endsWith(u'.' + m_zone);
    if (!inZone) {
        forwardQuery(clientMac, clientIp, clientPort, dns.toByteArray(), questionEnd);
        return;
    }

    const QString label = qname == m_zone ? QString() : qname.left(qname.size() - m_zone.size() - 1);
    quint32 addr = 0;
    if (!label.isEmpty() && !label.contains(u'.'))
        addr = addressForHost(label);

    if (addr == 0) {
        // NXDOMAIN for unknown names, NODATA for known ones without an
        // address. The apex always exists: NXDOMAIN for it would deny every
        // name below (RFC 8020).
        const bool known = !label.contains(u'.') && std::find(m_hostByMac.cbegin(), m_hostByMac.cend(), label) != m_hostByMac.cend();
        const bool exists = label.isEmpty() || known;
        buildResponse(exists ? 0 : 3, true, {}, 0);
        if (exists)
            qCDebug(KEMU) << "DnsServer: NODATA for" << qname;
        else
            qCDebug(KEMU) << "DnsServer: NXDOMAIN for" << qname;
        return;
    }

    if (qtype != kDnsTypeA && qtype != kDnsTypeAny && qtype != kDnsTypeAaaa) {
        buildResponse(0, true, {}, 0); // NODATA for other types
        return;
    }

    QByteArray answers;
    int count = 0;
    if (qtype == kDnsTypeA || qtype == kDnsTypeAny) {
        put16(answers, 0xc00c); // name: pointer to the question
        put16(answers, kDnsTypeA);
        put16(answers, kDnsClassIn);
        put32(answers, kDefaultTtl);
        put16(answers, 4);
        put32(answers, addr);
        ++count;
    }
    // AAAA: NODATA - the virtual network is IPv4-only.

    qCDebug(KEMU) << "DnsServer: A" << qname << "->" << QHostAddress(addr).toString();
    buildResponse(0, true, answers, count);
}

void DnsServer::forwardQuery(const QByteArray &clientMac, quint32 clientIp, quint16 clientPort, const QByteArray &dnsPayload, qsizetype questionEnd)
{
    const quint16 id = get16(dnsPayload, 0);

    if (!m_upstream || m_upstreamIp == 0) {
        // REFUSED on isolated networks, SERVFAIL if no resolver was found.
        const quint16 rcode = m_forwardUpstream ? 2 : 5;
        qCDebug(KEMU) << "DnsServer: not forwarding query id" << id << "- rcode" << rcode;
        QByteArray response = dnsPayload;
        quint16 rflags = get16(response, 2);
        rflags = (rflags & 0x0100) | 0x8000 | rcode;
        qToBigEndian(rflags, response.data() + 2);
        sendResponse(clientMac, clientIp, clientPort, response);
        return;
    }

    if (m_pending.size() >= kMaxPendingQueries || m_pendingByClient.value(clientMac) >= kMaxPendingPerClient) {
        qCDebug(KEMU) << "DnsServer: too many pending queries, dropping id" << id;
        return;
    }

    // Own transaction ids: guest ids may collide and must not be trusted.
    quint16 upstreamId;
    do {
        upstreamId = static_cast<quint16>(QRandomGenerator::global()->bounded(0x10000u));
    } while (m_pending.contains(upstreamId));

    QByteArray query = dnsPayload;
    clampEdnsPayloadSize(query);
    qToBigEndian(upstreamId, query.data());

    const quint64 serial = ++m_nextSerial;
    m_pending.insert(upstreamId, {clientMac, clientIp, clientPort, id, dnsPayload.mid(12, questionEnd + 4 - 12), serial});
    ++m_pendingByClient[clientMac];
    QTimer::singleShot(kUpstreamTimeoutMs, this, [this, upstreamId, serial]() {
        const auto it = m_pending.find(upstreamId);
        if (it != m_pending.end() && it->serial == serial)
            erasePending(it);
    });

    qCDebug(KEMU) << "DnsServer: forwarding query id" << id << "as" << upstreamId << "to" << QHostAddress(m_upstreamIp).toString();
    m_upstream->writeDatagram(query, QHostAddress(m_upstreamIp), m_upstreamPort);
}

void DnsServer::erasePending(QHash<quint16, PendingQuery>::iterator it)
{
    const auto count = m_pendingByClient.find(it->clientMac);
    if (count != m_pendingByClient.end() && --count.value() <= 0)
        m_pendingByClient.erase(count);
    m_pending.erase(it);
}

void DnsServer::onUpstreamReadyRead()
{
    while (m_upstream->hasPendingDatagrams()) {
        const QNetworkDatagram datagram = m_upstream->receiveDatagram();
        bool isIpv4 = false;
        if (datagram.senderAddress().toIPv4Address(&isIpv4) != m_upstreamIp || !isIpv4 || datagram.senderPort() != m_upstreamPort)
            continue;

        QByteArray answer = datagram.data();
        if (answer.size() < 12)
            continue;
        const auto it = m_pending.find(get16(answer, 0));
        if (it == m_pending.end() || answer.mid(12, it->question.size()) != it->question)
            continue;
        const PendingQuery pending = it.value();
        erasePending(it);

        qToBigEndian(pending.clientId, answer.data());
        if (answer.size() > kMaxUdpPayload) {
            // Header and question only, flagged as truncated (TC).
            answer.truncate(12 + pending.question.size());
            qToBigEndian<quint16>(get16(answer, 2) | 0x0200, answer.data() + 2);
            qToBigEndian<quint16>(1, answer.data() + 4);
            qToBigEndian<quint16>(0, answer.data() + 6);
            qToBigEndian<quint16>(0, answer.data() + 8);
            qToBigEndian<quint16>(0, answer.data() + 10);
        }
        qCDebug(KEMU) << "DnsServer: relayed upstream answer for id" << pending.clientId;
        sendResponse(pending.clientMac, pending.clientIp, pending.clientPort, answer);
    }
}

void DnsServer::sendResponse(const QByteArray &clientMac, quint32 clientIp, quint16 clientPort, const QByteArray &dnsPayload)
{
    Q_EMIT frameReady(udpFrame({
        .dstMac = clientMac,
        .srcMac = m_serverMac,
        .srcIp = m_serverIp,
        .dstIp = clientIp,
        .srcPort = kDnsPort,
        .dstPort = clientPort,
        .payload = dnsPayload,
    }));
}
