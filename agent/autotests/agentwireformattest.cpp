/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// The wire format both ends share: framing, the CBOR rules of section 4.2,
// the scan mode of section 5.3 and typed field access.

#include <QCborArray>
#include <QTest>
#include <QtEndian>

#include <cstring>
#include <limits>

#include "wireformat.h"

using namespace Qt::StringLiterals;
using namespace KemuAgentProtocol;

namespace
{
QByteArray rawFrame(quint16 type, const QByteArray &body)
{
    QByteArray frame(HeaderSize, Qt::Uninitialized);
    std::memcpy(frame.data(), Magic, 4);
    qToLittleEndian<quint16>(type, frame.data() + 4);
    qToLittleEndian<quint16>(0, frame.data() + 6);
    qToLittleEndian<quint32>(quint32(body.size()), frame.data() + 8);
    return frame + body;
}
} // namespace

class WireFormatTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void encodesHeader()
    {
        const QByteArray frame = encodeFrame(ClipboardOffer, QCborMap{{u"serial"_s, 3}});
        QCOMPARE(frame.left(4), QByteArray("KEMU"));
        QCOMPARE(qFromLittleEndian<quint16>(frame.constData() + 4), quint16(0x0100));
        QCOMPARE(qFromLittleEndian<quint16>(frame.constData() + 6), quint16(0));
        QCOMPARE(qFromLittleEndian<quint32>(frame.constData() + 8), quint32(frame.size() - 12));
    }

    void emptyBodyIsEmptyMap()
    {
        const QByteArray frame = encodeFrame(HelloRequest);
        QCOMPARE(frame.size(), 12);
        FrameReader reader;
        reader.append(frame);
        Frame decoded;
        QCOMPARE(reader.next(&decoded), FrameReader::Result::Frame);
        QCOMPARE(decoded.type, quint16(HelloRequest));
        QVERIFY(decoded.body.isEmpty());
    }

    // Appendix D.1 of the specification.
    void decodesSpecExample()
    {
        FrameReader reader;
        reader.append(
            QByteArray::fromHex("4B454D55"
                                "0400"
                                "0000"
                                "05000000"
                                "A1"
                                "626964"
                                "07"));
        Frame frame;
        QCOMPARE(reader.next(&frame), FrameReader::Result::Frame);
        QCOMPARE(frame.type, quint16(Ping));
        QCOMPARE(Fields::uint(frame.body, "id"_L1), std::optional<quint64>(7));
        QVERIFY(!reader.hasPartial());
    }

    void reassemblesSplitInput()
    {
        const QByteArray stream = encodeFrame(Ping, QCborMap{{u"id"_s, 1}}) + encodeFrame(Pong, QCborMap{{u"id"_s, 2}});
        FrameReader reader;
        QList<Frame> frames;
        for (const char byte : stream) {
            reader.append(QByteArrayView(&byte, 1));
            Frame frame;
            const auto result = reader.next(&frame);
            QVERIFY(result != FrameReader::Result::Error);
            if (result == FrameReader::Result::Frame)
                frames.append(frame);
        }
        QCOMPARE(frames.size(), 2);
        QCOMPARE(frames.at(1).type, quint16(Pong));
        QCOMPARE(Fields::uint(frames.at(1).body, "id"_L1), std::optional<quint64>(2));
    }

    void sameKeyInDifferentMaps()
    {
        // {"a": {"a": 1}, "b": [{"a": 2}, {"a": 3}]}
        const auto decoded = decodeBody(QByteArray::fromHex("A2 6161 A1 6161 01 6162 82 A1 6161 02 A1 6161 03"));
        QVERIFY(decoded);
        QCOMPARE(Fields::map(*decoded, "a"_L1)->value("a"_L1).toInteger(), 1);
    }

    void integersAtTheEdgesOfTheRange()
    {
        const auto decoded = decodeBody(QByteArray::fromHex("A2 61 61 1B 7FFFFFFFFFFFFFFF 61 62 3B 7FFFFFFFFFFFFFFF"));
        QVERIFY(decoded);
        QCOMPARE(Fields::integer(*decoded, "a"_L1), std::optional(std::numeric_limits<qint64>::max()));
        QCOMPARE(Fields::integer(*decoded, "b"_L1), std::optional(std::numeric_limits<qint64>::min()));
        QCOMPARE(Fields::uint(*decoded, "a"_L1), std::optional(quint64(std::numeric_limits<qint64>::max())));
        QCOMPARE(Fields::uint(*decoded, "b"_L1), std::nullopt);
    }

    void rejectsMalformed_data()
    {
        QTest::addColumn<QByteArray>("input");
        QTest::newRow("wrong magic") << QByteArray("KEMX\x04\x00\x00\x00\x00\x00\x00\x00", 12);
        QTest::newRow("wrong magic early") << QByteArray("XY");
        QByteArray tooLong = rawFrame(Ping, {});
        qToLittleEndian<quint32>(MaxBodySize + 1, tooLong.data() + 8);
        QTest::newRow("too long") << tooLong;
        QTest::newRow("array body") << rawFrame(Ping, QByteArray::fromHex("80"));
        QTest::newRow("indefinite map") << rawFrame(Ping, QByteArray::fromHex("BF626964 07 FF"));
        QTest::newRow("indefinite text") << rawFrame(Ping, QByteArray::fromHex("A1 626964 7F 6161 FF"));
        QTest::newRow("tag") << rawFrame(Ping, QByteArray::fromHex("A1 626964 C1 00"));
        QTest::newRow("undefined") << rawFrame(Ping, QByteArray::fromHex("A1 626964 F7"));
        QTest::newRow("integer key") << rawFrame(Ping, QByteArray::fromHex("A1 01 01"));
        QTest::newRow("trailing bytes") << rawFrame(Ping, QByteArray::fromHex("A0 00"));
        QTest::newRow("integer above 2^63 - 1") << rawFrame(Ping, QByteArray::fromHex("A1 626964 1B 8000000000000000"));
        QTest::newRow("integer below -2^63") << rawFrame(Ping, QByteArray::fromHex("A1 626964 3B 8000000000000000"));
        QTest::newRow("integer -2^64") << rawFrame(Ping, QByteArray::fromHex("A1 626964 3B FFFFFFFFFFFFFFFF"));
        QTest::newRow("repeated key") << rawFrame(Ping, QByteArray::fromHex("A2 626964 01 626964 02"));
        QTest::newRow("repeated key in a nested map") << rawFrame(Ping, QByteArray::fromHex("A1 6161 A3 6162 01 6163 02 6162 03"));
        QTest::newRow("truncated body") << rawFrame(Ping, QByteArray::fromHex("A1 626964"));

        // Nine levels: the body map and eight arrays below it.
        QByteArray deep = QByteArray::fromHex("A1 6161");
        for (int i = 0; i < 8; ++i)
            deep += QByteArray::fromHex("81");
        deep += QByteArray::fromHex("00");
        QTest::newRow("too deep") << rawFrame(Ping, deep);

        QByteArray longText = QByteArray::fromHex("A1 6161 791001"); // text of 4097 bytes
        longText += QByteArray(4097, 'x');
        QTest::newRow("text too long") << rawFrame(Ping, longText);
    }

    void rejectsMalformed()
    {
        QFETCH(QByteArray, input);
        FrameReader reader;
        reader.append(input);
        Frame frame;
        QString error;
        QCOMPARE(reader.next(&frame, &error), FrameReader::Result::Error);
        QVERIFY(!error.isEmpty());
    }

    void acceptsLimits()
    {
        // Eight levels: the body map and seven arrays.
        QByteArray deep = QByteArray::fromHex("A1 6161");
        for (int i = 0; i < 7; ++i)
            deep += QByteArray::fromHex("81");
        deep += QByteArray::fromHex("F6"); // null
        QVERIFY(decodeBody(deep));

        QByteArray text = QByteArray::fromHex("A1 6161 791000");
        text += QByteArray(4096, 'x');
        QVERIFY(decodeBody(text));

        // Large byte strings are fine.
        QByteArray bytes = QByteArray::fromHex("A1 6161 5A00100000");
        bytes += QByteArray(1 << 20, '\0');
        QVERIFY(decodeBody(bytes));

        // Floats of every width, true, false, null, negative integers.
        QVERIFY(decodeBody(QByteArray::fromHex("A6 6161 F93C00 6162 FA3F800000 6163 FB3FF0000000000000 6164 F5 6165 F4 6166 20")));
    }

    // The host looks for HELLO after it started or lost step (section 5.3).
    void scanFindsHello()
    {
        FrameReader reader;
        reader.startScan({Hello}, [](const Frame &frame) {
            const auto nonce = Fields::bytes(frame.body, "nonce"_L1);
            return nonce && nonce->size() == NonceSize;
        });
        const QByteArray nonce("0123456789abcdef");

        QByteArray input = "garbage KEM";
        input += encodeFrame(ClipboardData, QCborMap{{u"id"_s, 1}, {u"data"_s, QByteArray("KEMU")}});
        input += encodeFrame(Hello, QCborMap{{u"nonce"_s, QByteArray("short")}});
        input += rawFrame(Hello, QByteArray::fromHex("BF FF")); // indefinite map
        QByteArray huge = rawFrame(Hello, {});
        qToLittleEndian<quint32>(MaxHandshakeBodySize + 1, huge.data() + 8);
        input += huge;
        input += encodeFrame(Hello, QCborMap{{u"nonce"_s, nonce}});
        input += encodeFrame(Ping, QCborMap{{u"id"_s, 9}});

        reader.append(input);
        Frame frame;
        QCOMPARE(reader.next(&frame), FrameReader::Result::Frame);
        QCOMPARE(frame.type, quint16(Hello));
        QCOMPARE(Fields::bytes(frame.body, "nonce"_L1), std::optional(nonce));
        QVERIFY(!reader.isScanning());
        // Back in normal mode, the next frame follows directly.
        QCOMPARE(reader.next(&frame), FrameReader::Result::Frame);
        QCOMPARE(frame.type, quint16(Ping));
        QCOMPARE(reader.next(&frame), FrameReader::Result::NeedMore);
    }

    // The agent looks for WELCOME or HELLO_REQUEST after its HELLO.
    void scanFindsWelcome()
    {
        FrameReader reader;
        const QByteArray nonce("0123456789abcdef");
        reader.startScan({Welcome, HelloRequest}, [&](const Frame &frame) {
            return frame.type == HelloRequest || Fields::bytes(frame.body, "nonce"_L1) == nonce;
        });

        QByteArray input = "garbage KEM";
        input += encodeFrame(ClipboardData, QCborMap{{u"id"_s, 1}, {u"data"_s, QByteArray("KEMU")}});
        input += encodeFrame(Welcome, QCborMap{{u"nonce"_s, QByteArray("fedcba9876543210")}});
        input += rawFrame(Welcome, QByteArray::fromHex("BF FF")); // indefinite map
        QByteArray huge = rawFrame(Welcome, {});
        qToLittleEndian<quint32>(MaxHandshakeBodySize + 1, huge.data() + 8);
        input += huge;
        input += encodeFrame(Welcome, QCborMap{{u"nonce"_s, nonce}});
        input += encodeFrame(Policy, QCborMap{{u"clipboard"_s, true}});

        reader.append(input);
        Frame frame;
        QCOMPARE(reader.next(&frame), FrameReader::Result::Frame);
        QCOMPARE(frame.type, quint16(Welcome));
        QCOMPARE(Fields::bytes(frame.body, "nonce"_L1), std::optional(nonce));
        QVERIFY(!reader.isScanning());
        // Back in normal mode, the next frame follows directly.
        QCOMPARE(reader.next(&frame), FrameReader::Result::Frame);
        QCOMPARE(frame.type, quint16(Policy));
        QCOMPARE(reader.next(&frame), FrameReader::Result::NeedMore);
    }

    void scanKeepsMagicPrefix()
    {
        FrameReader reader;
        reader.startScan({HelloRequest}, [](const Frame &) {
            return true;
        });
        const QByteArray frame = encodeFrame(HelloRequest);
        reader.append(QByteArray(QByteArray("noise") + frame.left(2)));
        Frame decoded;
        QCOMPARE(reader.next(&decoded), FrameReader::Result::NeedMore);
        reader.append(frame.mid(2));
        QCOMPARE(reader.next(&decoded), FrameReader::Result::Frame);
        QCOMPARE(decoded.type, quint16(HelloRequest));
    }

    void scanGivesUpOnIncompleteCandidate()
    {
        FrameReader reader;
        reader.startScan({HelloRequest}, [](const Frame &) {
            return true;
        });
        // A stale header promising ten bytes that never come.
        reader.append(rawFrame(HelloRequest, {}).replace(8, 1, "\x0a"));
        Frame frame;
        QCOMPARE(reader.next(&frame), FrameReader::Result::NeedMore);
        QVERIFY(reader.hasPartial());
        reader.expirePartial();
        QCOMPARE(reader.next(&frame), FrameReader::Result::NeedMore);
        reader.append(encodeFrame(HelloRequest));
        QCOMPARE(reader.next(&frame), FrameReader::Result::Frame);
    }

    void normalModeReportsPartial()
    {
        FrameReader reader;
        const QByteArray frame = encodeFrame(Ping, QCborMap{{u"id"_s, 5}});
        reader.append(frame.left(frame.size() - 1));
        Frame decoded;
        QCOMPARE(reader.next(&decoded), FrameReader::Result::NeedMore);
        QVERIFY(reader.hasPartial());
        reader.expirePartial();
        QVERIFY(!reader.hasPartial());
    }

    void fieldAccess()
    {
        const QCborMap map{{u"n"_s, -1}, {u"u"_s, 5}, {u"t"_s, u"x"_s}, {u"z"_s, QCborValue(nullptr)}, {u"l"_s, QCborArray{u"a"_s, 1}}, {u"f"_s, 1.5}};
        QVERIFY(!Fields::uint(map, "n"_L1));
        QCOMPARE(Fields::integer(map, "n"_L1), std::optional<qint64>(-1));
        QCOMPARE(Fields::uint(map, "u"_L1), std::optional<quint64>(5));
        QVERIFY(!Fields::uint(map, "t"_L1));
        QVERIFY(!Fields::text(map, "z"_L1));
        QVERIFY(!Fields::text(map, "missing"_L1));
        QVERIFY(!Fields::textList(map, "l"_L1));
        QCOMPARE(Fields::number(map, "f"_L1), std::optional<double>(1.5));
        QCOMPARE(Fields::number(map, "u"_L1), std::optional<double>(5.0));
    }
};

QTEST_GUILESS_MAIN(WireFormatTest)

#include "agentwireformattest.moc"
