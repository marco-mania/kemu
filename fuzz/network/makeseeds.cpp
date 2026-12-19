/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Writes the seed inputs of the netstack target and its dictionary, the same
// on every run: what guests do on a virtual network, from a DHCP lease to
// name lookups of each other, ARP and ping, and frames the services must
// ignore.
//
// Usage: fuzz_makeseeds <directory>
// Writes <directory>/netstack/<name> and <directory>/net.dict.

#include <QDir>
#include <QFile>

#include <cstdio>

#include "netframes.h"
#include "netfuzz.h"

using namespace NetFrames;
using namespace NetFuzz;
using namespace Qt::StringLiterals;

namespace
{

QString g_root;
bool g_ok = true;

constexpr quint8 Discover = 1;
constexpr quint8 Request = 3;
constexpr quint8 Decline = 4;
constexpr quint8 Release = 7;
constexpr quint8 Inform = 8;

constexpr quint16 TypeA = 1;
constexpr quint16 TypePtr = 12;
constexpr quint16 TypeMx = 15;
constexpr quint16 TypeAaaa = 28;
constexpr quint16 TypeAny = 255;

// An input of the netstack target, built frame by frame.
class Input
{
public:
    explicit Input(quint8 setup = PoolSizes - 1)
        : m_bytes(1, char(setup))
    {
    }

    Input &send(int guest, const QByteArray &frame)
    {
        m_bytes.append(char(guest));
        m_bytes.append(char(frame.size() & 0xff)).append(char(frame.size() >> 8));
        m_bytes += frame;
        return *this;
    }

    // DISCOVER and REQUEST of the address the pool gives first.
    Input &lease(int guest, quint32 address = PoolStart)
    {
        send(guest, dhcpFrame({.type = Discover, .clientMac = guestMac(guest)}));
        return send(guest, dhcpFrame({.type = Request, .clientMac = guestMac(guest), .requestedIp = address}));
    }

    Input &ask(int guest, const QByteArray &query)
    {
        return send(guest, udpFrame(guestMac(guest), DnsMac, PoolStart + guest, DnsIp, 40000, 53, query));
    }

    [[nodiscard]] QByteArray bytes() const
    {
        return m_bytes;
    }

private:
    QByteArray m_bytes;
};

void write(const QString &name, const QByteArray &data)
{
    const QString dir = g_root + u"/netstack"_s;
    QDir().mkpath(dir);
    QFile file(dir + u'/' + name);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(data) != data.size()) {
        std::fprintf(stderr, "cannot write %s\n", qPrintable(file.fileName()));
        g_ok = false;
    }
}

QByteArray encodeName(const QString &name)
{
    QByteArray encoded;
    for (const QString &label : name.split(u'.', Qt::SkipEmptyParts))
        encoded.append(char(label.size())).append(label.toLatin1());
    return encoded.append(char(0));
}

QByteArray query(const QString &name, quint16 type, quint16 id = 0x4242)
{
    QByteArray message;
    put16(message, id);
    put16(message, 0x0100); // recursion desired
    put16(message, 1);
    put16(message, 0);
    put16(message, 0);
    put16(message, 0);
    message += encodeName(name);
    put16(message, type);
    put16(message, 1);
    return message;
}

QByteArray withEdns(QByteArray message, quint16 udpSize)
{
    set16(message, 10, 1);
    message.append(char(0));
    put16(message, 41);
    put16(message, udpSize);
    put32(message, 0);
    put16(message, 0);
    return message;
}

QString reverseName(quint32 address)
{
    return u"%1.%2.%3.%4.in-addr.arpa"_s.arg(address & 0xff).arg(address >> 8 & 0xff).arg(address >> 16 & 0xff).arg(address >> 24);
}

QString hostName(int guest)
{
    return guestName(guest) + u'.' + Zone;
}

// An ICMP echo request to the gateway, with IPv4 options if asked.
QByteArray ping(int guest, const QByteArray &options = {})
{
    QByteArray icmp;
    icmp.append(char(8)).append(char(0));
    put16(icmp, 0);
    put32(icmp, 0x00010001);
    icmp += "kemu-fuzz";
    set16(icmp, 2, ipChecksum(icmp + (icmp.size() % 2 ? QByteArray(1, 0) : QByteArray())));

    QByteArray ip;
    ip.append(char(0x45 + options.size() / 4)).append(char(0));
    put16(ip, quint16(20 + options.size() + icmp.size()));
    put32(ip, 0);
    ip.append(char(64)).append(char(1));
    put16(ip, 0);
    put32(ip, PoolStart + guest);
    put32(ip, Gateway);
    ip += options;
    set16(ip, 10, ipChecksum(ip));

    QByteArray frame = GatewayMac + guestMac(guest);
    put16(frame, 0x0800);
    return frame + ip + icmp;
}

void writeDhcp()
{
    write(u"dhcp-lease"_s, Input().lease(0).bytes());
    write(u"dhcp-two-guests"_s, Input().lease(0).lease(1, PoolStart + 1).bytes());
    write(u"dhcp-pool-exhausted"_s, Input(0).lease(0).send(1, dhcpFrame({.type = Discover, .clientMac = guestMac(1)})).bytes());
    write(u"dhcp-wrong-address"_s,
          Input().send(0, dhcpFrame({.type = Request, .clientMac = guestMac(0), .requestedIp = NetFrames::ipv4(192, 168, 1, 5)})).bytes());

    // Renewal: unicast to the server's own address, ciaddr set.
    QByteArray renew = dhcpFrame({.type = Request, .clientMac = guestMac(0), .ciaddr = PoolStart});
    renew.replace(0, 6, DhcpMac);
    set16(renew, 30, quint16(DhcpIp >> 16));
    set16(renew, 32, quint16(DhcpIp));
    set16(renew, 24, 0);
    set16(renew, 24, ipChecksum(renew.mid(14, 20)));
    write(u"dhcp-renew"_s, Input().lease(0).send(0, renew).bytes());

    write(u"dhcp-release"_s, Input().lease(0).send(0, dhcpFrame({.type = Release, .clientMac = guestMac(0), .ciaddr = PoolStart})).lease(1).bytes());
    write(u"dhcp-decline"_s,
          Input()
              .send(0, dhcpFrame({.type = Discover, .clientMac = guestMac(0)}))
              .send(0, dhcpFrame({.type = Decline, .clientMac = guestMac(0), .requestedIp = PoolStart}))
              .lease(0, PoolStart + 1)
              .bytes());
    write(u"dhcp-inform"_s, Input().send(0, dhcpFrame({.type = Inform, .clientMac = guestMac(0), .ciaddr = PoolStart + 5})).bytes());

    // Host name, client identifier, parameter list and maximum size.
    const QByteArray options = QByteArray::fromHex(
        "0c05616c706861"
        "3d0701525400000001"
        "37050103060f77"
        "39020240");
    write(u"dhcp-options"_s, Input().send(0, dhcpFrame({.type = Discover, .clientMac = guestMac(0), .flags = 0x8000, .extraOptions = options})).bytes());
    write(u"dhcp-no-dhcp"_s, Input(NoDhcp).lease(0).ask(0, query(hostName(0), TypeA)).bytes());
}

void writeDns()
{
    write(u"dns-names"_s,
          Input()
              .lease(0)
              .ask(1, query(hostName(0), TypeA))
              .ask(1, query(hostName(0), TypeAaaa))
              .ask(1, query(hostName(0), TypeAny))
              .ask(1, query(guestName(0), TypeA))
              .ask(1, query(hostName(1), TypeA))
              .ask(1, query(u"nobody."_s + Zone, TypeA))
              .ask(1, query(hostName(0), TypeMx))
              .bytes());
    write(u"dns-reverse"_s, Input().lease(0).ask(1, query(reverseName(PoolStart), TypePtr)).ask(1, query(reverseName(PoolStart + 7), TypePtr)).bytes());
    write(u"dns-outside"_s, Input().ask(0, query(u"example.org"_s, TypeA)).ask(0, withEdns(query(u"example.org"_s, TypeAaaa), 4096)).bytes());
    write(u"dns-edns"_s, Input().lease(0).ask(1, withEdns(query(hostName(0), TypeA), 1232)).bytes());

    // A second question and a pointer in place of a name.
    QByteArray twoQuestions = query(hostName(0), TypeA);
    set16(twoQuestions, 4, 2);
    twoQuestions += encodeName(hostName(1));
    put16(twoQuestions, TypeA);
    put16(twoQuestions, 1);
    QByteArray pointer = query(hostName(0), TypeA);
    pointer += QByteArray::fromHex("c00c00010001");
    set16(pointer, 4, 2);
    write(u"dns-malformed"_s, Input().lease(0).ask(1, twoQuestions).ask(1, pointer).ask(1, query(hostName(0), TypeA).first(20)).bytes());
}

void writeOthers()
{
    write(u"arp"_s,
          Input()
              .send(0, arpRequest(guestMac(0), PoolStart, Gateway))
              .send(0, arpRequest(guestMac(0), PoolStart, DhcpIp))
              .send(0, arpRequest(guestMac(0), PoolStart, DnsIp))
              .send(0, arpRequest(guestMac(0), PoolStart, PoolStart + 1))
              .send(0, arpFrame(2, guestMac(0), PoolStart, Gateway))
              .bytes());
    write(u"ping"_s, Input().send(0, ping(0)).send(1, ping(1, QByteArray::fromHex("01010100"))).bytes());

    // What the services must leave alone: short frames, IPv6, a VLAN tag,
    // a fragment, and UDP to the wrong port.
    QByteArray ipv6 = DnsMac + guestMac(0);
    put16(ipv6, 0x86dd);
    ipv6 += QByteArray(40, 0);
    QByteArray vlan = dhcpFrame({.type = Discover, .clientMac = guestMac(0)});
    vlan.insert(12, QByteArray::fromHex("81000001"));
    QByteArray fragment = dhcpFrame({.type = Discover, .clientMac = guestMac(0)});
    set16(fragment, 20, 0x2000);
    write(u"ignored"_s,
          Input()
              .send(0, guestMac(0))
              .send(0, ipv6)
              .send(0, vlan)
              .send(0, fragment)
              .send(0, udpFrame(guestMac(0), DnsMac, PoolStart, DnsIp, 40000, 5353, query(hostName(0), TypeA)))
              .bytes());
}

// Byte strings for libFuzzer's -dict, as name="\xNN…" lines.
void writeDictionary()
{
    // With QStringBuilder, a deduced return type would refer to line.
    const auto entry = [](const char *name, const QByteArray &bytes) -> QByteArray {
        QByteArray line = QByteArray(name) + "=\"";
        for (const char c : bytes)
            line += "\\x" + QByteArray::number(quint8(c), 16).rightJustified(2, '0');
        return line + "\"\n";
    };
    const auto address = [](quint32 ip) {
        QByteArray bytes;
        put32(bytes, ip);
        return bytes;
    };

    QByteArray dict;
    dict += entry("ipv4", QByteArray::fromHex("0800"));
    dict += entry("arp", QByteArray::fromHex("0806"));
    dict += entry("ip_header", QByteArray::fromHex("4500"));
    dict += entry("dhcp_ports", QByteArray::fromHex("00440043"));
    dict += entry("dns_port", QByteArray::fromHex("0035"));
    dict += entry("dhcp_cookie", QByteArray::fromHex("63825363"));
    dict += entry("dhcp_end", QByteArray::fromHex("ff"));
    dict += entry("gateway", address(Gateway));
    dict += entry("dhcp_server", address(DhcpIp));
    dict += entry("dns_server", address(DnsIp));
    dict += entry("pool", address(PoolStart));
    dict += entry("broadcast", QByteArray(6, char(0xff)));
    dict += entry("gateway_mac", GatewayMac);
    dict += entry("dhcp_mac", DhcpMac);
    dict += entry("dns_mac", DnsMac);
    dict += entry("zone", encodeName(Zone));
    dict += entry("reverse_zone", encodeName(u"in-addr.arpa"_s));
    dict += entry("name_pointer", QByteArray::fromHex("c00c"));
    for (int guest = 0; guest < GuestCount; ++guest)
        dict += entry(qPrintable(guestName(guest)), encodeName(guestName(guest)).chopped(1));

    QFile file(g_root + u"/net.dict"_s);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(dict) != dict.size()) {
        std::fprintf(stderr, "cannot write %s\n", qPrintable(file.fileName()));
        g_ok = false;
    }
}

}

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <directory>\n", argv[0]);
        return 2;
    }
    g_root = QFile::decodeName(argv[1]);
    if (!QDir().mkpath(g_root)) {
        std::fprintf(stderr, "cannot create %s\n", argv[1]);
        return 1;
    }

    writeDhcp();
    writeDns();
    writeOthers();
    writeDictionary();
    return g_ok ? 0 : 1;
}
