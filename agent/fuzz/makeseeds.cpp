/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Writes the seed inputs of the fuzz targets and their dictionary, the same
// on every run: one message of each type with the fields of the
// specification, the edge cases of section 4.2 and streams for the reader.
//
// Usage: fuzz_makeseeds <directory>
// Writes <directory>/<target>/<name> and <directory>/agent.dict.

#include <QCborArray>
#include <QCborMap>
#include <QDir>
#include <QFile>
#include <QSet>

#include <cstdio>
#include <cstring>
#include <functional>

#include "fuzz.h"

using namespace KemuAgentProtocol;
using namespace Qt::StringLiterals;

namespace
{

QString g_root;
bool g_ok = true;

void write(const QString &target, const QString &name, const QByteArray &data)
{
    const QString dir = g_root + u'/' + target;
    QDir().mkpath(dir);
    QFile file(dir + u'/' + name);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(data) != data.size()) {
        std::fprintf(stderr, "cannot write %s\n", qPrintable(file.fileName()));
        g_ok = false;
    }
}

const QByteArray Nonce("0123456789abcdef");
const QCborArray AllCapabilities{Capability::Clipboard,
                                 Capability::ClipboardPrimary,
                                 Capability::ClipboardFiles,
                                 Capability::DisplayLayout,
                                 Capability::DisplayGraphics};

struct Message {
    QString name;
    quint16 type;
    QCborMap body;
};

// One message of each type, with every field of the specification.
QList<Message> messages()
{
    const QCborMap output{
        {u"name"_s, u"Virtual-1"_s},
        {u"head"_s, 0},
        {u"enabled"_s, true},
        {u"x"_s, 0},
        {u"y"_s, 0},
        {u"width"_s, 1536},
        {u"height"_s, 864},
        {u"mode"_s, QCborMap{{u"width"_s, 1920}, {u"height"_s, 1080}, {u"refresh"_s, 60000}}},
        {u"scale"_s, 1.25},
        {u"transform"_s, u"normal"_s},
        {u"primary"_s, true},
    };
    return {
        {u"hello"_s,
         Hello,
         {{u"nonce"_s, Nonce},
          {u"versions"_s, QCborArray{1}},
          {u"agent"_s, QCborMap{{u"name"_s, u"kemu-agent"_s}, {u"version"_s, u"0.4.2"_s}}},
          {u"capabilities"_s, AllCapabilities},
          {u"os"_s, QCborMap{{u"id"_s, u"fedora"_s}, {u"version_id"_s, u"43"_s}, {u"pretty_name"_s, u"Fedora Linux 43"_s}}},
          {u"session"_s, QCborMap{{u"type"_s, u"wayland"_s}, {u"desktop"_s, u"KDE"_s}}},
          {u"backends"_s, QCborMap{{u"clipboard"_s, u"ext-data-control"_s}}},
          {u"limits"_s, QCborMap{{u"max_transfer"_s, qint64(DefaultMaxTransfer)}}}}},
        {u"welcome"_s,
         Welcome,
         {{u"nonce"_s, Nonce},
          {u"version"_s, 1},
          {u"host"_s, QCborMap{{u"name"_s, u"KEMU"_s}, {u"version"_s, u"0.9.0"_s}}},
          {u"capabilities"_s, AllCapabilities},
          {u"limits"_s, QCborMap{{u"max_transfer"_s, qint64(DefaultMaxTransfer)}}}}},
        {u"hello-request"_s, HelloRequest, {}},
        {u"ping"_s, Ping, {{u"id"_s, 1}}},
        {u"pong"_s, Pong, {{u"id"_s, 1}}},
        {u"goodbye"_s, Goodbye, {}},
        {u"error"_s, Error, {{u"code"_s, Reason::BadMessage}, {u"message"_s, u"no serial"_s}, {u"type"_s, ClipboardOffer}, {u"id"_s, 7}}},
        {u"error-version"_s, Error, {{u"code"_s, Reason::UnsupportedVersion}, {u"nonce"_s, Nonce}, {u"versions"_s, QCborArray{1}}}},
        {u"policy"_s,
         Policy,
         {{u"clipboard"_s,
           QCborMap{{u"to_host"_s, true}, {u"to_guest"_s, true}, {u"primary"_s, false}, {u"files"_s, true}, {u"files_limit"_s, 256 * 1024 * 1024}}}}},
        {u"clipboard-offer"_s,
         ClipboardOffer,
         {{u"selection"_s, 0},
          {u"serial"_s, 3},
          {u"seen"_s, 2},
          {u"types"_s, QCborArray{u"text/plain;charset=utf-8"_s, u"text/plain"_s, u"image/png"_s, u"text/uri-list"_s}},
          {u"sizes"_s, QCborMap{{u"text/plain"_s, 12}}},
          {u"files"_s, QCborMap{{u"count"_s, 2}, {u"size"_s, 1024}}}}},
        {u"clipboard-release"_s, ClipboardRelease, {{u"selection"_s, 1}, {u"serial"_s, 4}}},
        {u"clipboard-request"_s, ClipboardRequest, {{u"id"_s, 5}, {u"selection"_s, 0}, {u"serial"_s, 3}, {u"type"_s, u"text/plain"_s}}},
        {u"clipboard-data"_s, ClipboardData, {{u"id"_s, 5}, {u"data"_s, QByteArray("hello, guest")}, {u"size"_s, 12}, {u"last"_s, true}}},
        {u"clipboard-fail"_s, ClipboardFail, {{u"id"_s, 5}, {u"reason"_s, Reason::TooLarge}, {u"message"_s, u"over the limit"_s}}},
        {u"clipboard-cancel"_s, ClipboardCancel, {{u"id"_s, 5}}},
        {u"file-list"_s, ClipboardFileList, {{u"id"_s, 6}, {u"selection"_s, 0}, {u"serial"_s, 3}, {u"start"_s, 0}}},
        {u"file-entries"_s,
         ClipboardFileEntries,
         {{u"id"_s, 6},
          {u"total"_s, 2},
          {u"entries"_s,
           QCborArray{QCborMap{{u"path"_s, u"docs"_s}, {u"type"_s, u"dir"_s}},
                      QCborMap{{u"path"_s, u"docs/a.txt"_s}, {u"type"_s, u"file"_s}, {u"size"_s, 5}, {u"mtime"_s, 1765900000}}}}}},
        {u"file-read"_s, ClipboardFileRead, {{u"id"_s, 8}, {u"selection"_s, 0}, {u"serial"_s, 3}, {u"file"_s, 1}, {u"offset"_s, 0}, {u"length"_s, 5}}},
        {u"file-data"_s, ClipboardFileData, {{u"id"_s, 8}, {u"data"_s, QByteArray("hello")}}},
        {u"display-layout"_s,
         DisplayLayout,
         {{u"generation"_s, 1},
          {u"space"_s, QCborMap{{u"x"_s, 0}, {u"y"_s, 0}, {u"width"_s, 1536}, {u"height"_s, 864}}},
          {u"outputs"_s, QCborArray{output, QCborMap{{u"name"_s, u"Virtual-2"_s}, {u"head"_s, 1}, {u"enabled"_s, false}}}},
          {u"source"_s, u"kscreen"_s}}},
        {u"display-layout-query"_s, DisplayLayoutQuery, {}},
        {u"graphics-info"_s,
         GraphicsInfo,
         {{u"capsets"_s, QCborArray{1, 2, 4}},
          {u"gl"_s, QCborMap{{u"renderer"_s, u"virgl (Mesa)"_s}, {u"vendor"_s, u"Mesa"_s}, {u"version"_s, u"4.6 (Core Profile) Mesa 25.2"_s}}}}},
    };
}

QCborMap nested(int levels)
{
    QCborMap map{{u"k"_s, 1}};
    for (int i = 1; i < levels; ++i)
        map = QCborMap{{u"k"_s, map}};
    return map;
}

// Section 4.2 at its edges, encoded by hand where Qt would not produce it.
void writeBodies()
{
    for (const Message &message : messages())
        write(u"decodebody"_s, message.name, encodeBody(message.body));

    write(u"decodebody"_s, u"empty"_s, {});
    write(u"decodebody"_s, u"nesting-8"_s, encodeBody(nested(8)));
    write(u"decodebody"_s, u"nesting-9"_s, encodeBody(nested(9)));
    write(u"decodebody"_s, u"text-4096"_s, encodeBody({{u"t"_s, QString(MaxTextSize, u'x')}}));
    write(u"decodebody"_s, u"text-4097"_s, encodeBody({{u"t"_s, QString(MaxTextSize + 1, u'x')}}));
    const QList<std::pair<QString, const char *>> raw{
        {u"half-float"_s, "a16166f93c00"},
        {u"single-float"_s, "a16166fa3f800000"},
        {u"uint64-max"_s, "a161751bffffffffffffffff"},
        {u"nint64-min"_s, "a1616e3bffffffffffffffff"},
        {u"indefinite-map"_s, "bf616101ff"},
        {u"indefinite-text"_s, "a161617f616161ff"},
        {u"indefinite-bytes"_s, "a161625f4161ff"},
        {u"indefinite-array"_s, "a161619f01ff"},
        {u"tag"_s, "a16174c11a00000000"},
        {u"undefined"_s, "a16175f7"},
        {u"simple-16"_s, "a16173f0"},
        {u"simple-255"_s, "a16173f8ff"},
        {u"integer-key"_s, "a10102"},
        {u"missing-value"_s, "a16161"},
        {u"duplicate-key"_s, "a2616101616102"},
        {u"invalid-utf8"_s, "a1617462c328"},
        {u"trailing-byte"_s, "a000"},
        {u"not-a-map"_s, "8101"},
    };
    for (const auto &[name, hex] : raw)
        write(u"decodebody"_s, name, QByteArray::fromHex(hex));
}

// The prefix of a framereader input (see framereader.cpp).
QByteArray readerSetup(bool scan, const QList<quint16> &types, int filter, const QList<int> &chunks, quint64 expiry, int repeat)
{
    const quint16 candidates[] = {Hello, Welcome, HelloRequest, Ping};
    quint8 mode = scan ? 1 : 0;
    for (int i = 0; i < 4; ++i) {
        if (types.contains(candidates[i]))
            mode |= 2 << i;
    }
    mode |= filter << 5;
    QByteArray setup(1, char(mode));
    setup += char(chunks.size() - 1);
    for (const int size : chunks)
        setup += char(size - 1); // sizes 1 to 192
    for (int i = 0; i < 8; ++i)
        setup += char(expiry >> (8 * i));
    setup += char(repeat - 1);
    return setup;
}

QByteArray rawFrame(quint16 type, quint32 length, const QByteArray &body)
{
    QByteArray frame(HeaderSize, Qt::Uninitialized);
    std::memcpy(frame.data(), Magic, 4);
    qToLittleEndian<quint16>(type, frame.data() + 4);
    qToLittleEndian<quint16>(0, frame.data() + 6);
    qToLittleEndian<quint32>(length, frame.data() + 8);
    return frame + body;
}

void writeStreams()
{
    QByteArray session;
    for (const Message &message : messages())
        session += encodeFrame(message.type, message.body);

    const QList<quint16> hello{Hello};
    const QList<quint16> welcome{Welcome, HelloRequest};
    write(u"framereader"_s, u"session"_s, readerSetup(false, {}, 0, {1}, 0, 1) + session);
    write(u"framereader"_s, u"session-chunked"_s, readerSetup(false, {}, 0, {7, 13, 1, 192}, 0, 1) + session);
    // About 80 KiB, past the compaction at 64 KiB.
    write(u"framereader"_s, u"session-repeated"_s, readerSetup(false, {}, 0, {100, 3}, 0, 64) + session);
    write(u"framereader"_s, u"wrong-magic"_s, readerSetup(false, {}, 0, {2}, 0, 1) + encodeFrame(Ping) + "KEMV");
    write(u"framereader"_s, u"too-long"_s, readerSetup(false, {}, 0, {5}, 0, 1) + rawFrame(Ping, MaxBodySize + 1, {}));
    write(u"framereader"_s, u"bad-body"_s, readerSetup(false, {}, 0, {1}, 0, 1) + rawFrame(Ping, 2, QByteArray::fromHex("bfff")));

    // Stale data before the handshake (section 5.3).
    QByteArray stale = "garbage KEM";
    stale += encodeFrame(ClipboardData, {{u"id"_s, 1}, {u"data"_s, QByteArray("KEMU")}});
    stale += encodeFrame(Hello, {{u"nonce"_s, QByteArray("fedcba9876543210")}});
    stale += rawFrame(Hello, 2, QByteArray::fromHex("bfff"));
    stale += rawFrame(Hello, MaxHandshakeBodySize + 1, {});
    const QByteArray found = encodeFrame(Hello, {{u"nonce"_s, Nonce}, {u"versions"_s, QCborArray{1}}}) + encodeFrame(Ping, {{u"id"_s, 1}});
    write(u"framereader"_s, u"scan-hello"_s, readerSetup(true, hello, 1, {3, 1, 17}, 0, 1) + stale + found);
    write(u"framereader"_s, u"scan-welcome"_s, readerSetup(true, welcome, 0, {1}, 0, 1) + "KE" + encodeFrame(HelloRequest) + encodeFrame(Policy));
    write(u"framereader"_s, u"scan-reject"_s, readerSetup(true, hello, 2, {64}, 0, 4) + stale + found);
    // A candidate that never completes, given up on.
    write(u"framereader"_s, u"scan-expire"_s, readerSetup(true, hello, 1, {14, 50}, 0x1, 1) + rawFrame(Hello, 200, "x") + found);
    write(u"framereader"_s, u"normal-expire"_s, readerSetup(false, {}, 0, {6}, 0x5, 1) + session.first(40) + session);
}

// Inputs for the roundtrip target, written as its operations (fuzz.h).
class Ops
{
public:
    Ops &type(quint16 type)
    {
        return u16(type);
    }
    Ops &op(RoundTrip::Op op)
    {
        m_data += char(op);
        return *this;
    }
    Ops &byte(quint8 value)
    {
        m_data += char(value);
        return *this;
    }
    Ops &u16(quint16 value)
    {
        return byte(value & 0xff).byte(value >> 8);
    }
    Ops &u64(quint64 value)
    {
        for (int i = 0; i < 8; ++i)
            byte(quint8(value >> (8 * i)));
        return *this;
    }
    Ops &key(const QByteArray &name)
    {
        m_data += char(1);
        m_data += char(name.size());
        m_data += name;
        return *this;
    }
    Ops &text(const QByteArray &text, int size = -1)
    {
        op(RoundTrip::Text).u16(size < 0 ? text.size() : size);
        m_data += text;
        return *this;
    }
    QByteArray data() const
    {
        return m_data;
    }

private:
    QByteArray m_data;
};

void writeBuilds()
{
    using namespace RoundTrip;
    write(u"roundtrip"_s, u"empty"_s, Ops().type(Ping).byte(0).data());
    write(u"roundtrip"_s,
          u"hello"_s,
          Ops()
              .type(Hello)
              .byte(3)
              .key("nonce")
              .op(Bytes)
              .u16(16)
              .key("versions")
              .op(Array)
              .byte(1)
              .op(SmallInteger)
              .byte(1)
              .key("agent")
              .op(Map)
              .byte(2)
              .key("name")
              .text("kemu-agent")
              .key("version")
              .text("0.4.2")
              .data());
    Ops deep = Ops().type(Policy).byte(1);
    for (int i = 0; i < MaxNesting; ++i)
        deep.key("k").op(Map).byte(1);
    write(u"roundtrip"_s, u"nesting-9"_s, deep.key("k").op(Null).data());
    write(u"roundtrip"_s, u"text-4096"_s, Ops().type(ClipboardData).byte(1).key("t").text({}, int(MaxTextSize)).data());
    write(u"roundtrip"_s, u"text-4097"_s, Ops().type(ClipboardData).byte(1).key("t").text({}, int(MaxTextSize + 1)).data());
    write(u"roundtrip"_s,
          u"invalid-items"_s,
          Ops()
              .type(Error)
              .byte(5)
              .key("u")
              .op(Undefined)
              .key("s")
              .op(Simple)
              .byte(16)
              .key("t")
              .op(Tagged)
              .u64(1)
              .op(Integer)
              .u64(0)
              .key("n")
              .op(Double)
              .u64(0x7ff8000000000001ull)
              .byte(0) // a key that is a value
              .op(SmallInteger)
              .byte(1)
              .op(True)
              .data());
}

QByteArray dictEntry(const QByteArray &bytes)
{
    QByteArray escaped;
    for (const char c : bytes) {
        if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\')
            escaped += c;
        else
            escaped += "\\x" + QByteArray(1, c).toHex();
    }
    return '"' + escaped + "\"\n";
}

QByteArray cborText(const QString &text)
{
    return QCborValue(text).toCbor();
}

// The protocol's magic, message types, field names and values, and the CBOR
// heads that section 4.2 turns on.
void writeDictionary()
{
    QByteArray dict = "# Generated by fuzz_makeseeds; see docs/fuzzing.md.\n";
    dict += dictEntry(QByteArray(Magic, 4));
    for (int type = 0; type <= 0xffff; ++type) {
        if (messageName(quint16(type)) != "unknown"_L1) {
            QByteArray le(2, Qt::Uninitialized);
            qToLittleEndian<quint16>(quint16(type), le.data());
            dict += dictEntry(le);
        }
    }
    QByteArray length(4, Qt::Uninitialized);
    for (const quint32 value : {MaxHandshakeBodySize, MaxHandshakeBodySize + 1, MaxBodySize, MaxBodySize + 1}) {
        qToLittleEndian<quint32>(value, length.data());
        dict += dictEntry(length);
    }

    const QByteArray heads = "a0 a1 bf ff 80 9f 60 7f 40 5f 791000 791001 c0 c1 d8 f4 f5 f6 f7 f0 f8 f9 fa fb 18 1b 3b";
    for (const QByteArray &head : heads.split(' '))
        dict += dictEntry(QByteArray::fromHex(head));

    QSet<QString> words;
    for (const Message &message : messages()) {
        const std::function<void(const QCborValue &)> collect = [&](const QCborValue &value) {
            if (value.isMap()) {
                const QCborMap map = value.toMap();
                for (auto it = map.cbegin(); it != map.cend(); ++it) {
                    words << it.key().toString();
                    collect(it.value());
                }
            } else if (value.isArray()) {
                for (const QCborValue &element : value.toArray())
                    collect(element);
            } else if (value.isString()) {
                words << value.toString();
            }
        };
        collect(message.body);
    }
    QStringList sorted(words.cbegin(), words.cend());
    sorted.sort();
    for (const QString &word : std::as_const(sorted))
        dict += dictEntry(cborText(word));

    QFile file(g_root + u"/agent.dict"_s);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(dict) != dict.size()) {
        std::fprintf(stderr, "cannot write %s\n", qPrintable(file.fileName()));
        g_ok = false;
    }
}

} // namespace

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <directory>\n", argv[0]);
        return 2;
    }
    g_root = QFile::decodeName(argv[1]);
    writeBodies();
    writeStreams();
    writeBuilds();
    writeDictionary();
    return g_ok ? 0 : 1;
}
