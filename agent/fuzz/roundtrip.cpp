/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// encodeFrame() against FrameReader: a body built from the input, within the
// rules of section 4.2 or not, goes through the builder and the reader. What
// conforms must come back unchanged, everything else must be refused.
//
// Input: the frame type, then the body as a sequence of the operations in
// RoundTrip::Op (fuzz.h), each followed by its arguments.

#include "fuzz.h"

#include <QString>

#include <bit>

using namespace KemuAgentProtocol;
using namespace RoundTrip;

namespace
{

// Two levels beyond what section 4.2 allows.
constexpr int MaxLevel = MaxNesting + 2;

// value as size bytes, least significant first (section 4.1).
QByteArray littleEndian(quint64 value, int size)
{
    QByteArray bytes;
    for (int i = 0; i < size; ++i)
        bytes += char(value >> (8 * i));
    return bytes;
}

QByteArray padded(FuzzInput &input, qsizetype size)
{
    QByteArray bytes = input.take(size).toByteArray();
    bytes.append(size - bytes.size(), 'a');
    return bytes;
}

QCborValue makeValue(FuzzInput &input, int level);

QCborMap makeMap(FuzzInput &input, int level)
{
    QCborMap map;
    const int count = input.byte() % 8;
    for (int i = 0; i < count; ++i) {
        // Mostly text keys, as section 4.2 wants them.
        const QCborValue key = input.byte() % 8 ? QCborValue(QString::fromUtf8(padded(input, input.byte()))) : makeValue(input, level + 1);
        map.insert(key, makeValue(input, level + 1));
    }
    return map;
}

QCborValue makeValue(FuzzInput &input, int level)
{
    Op op = Op(input.byte() % OpCount);
    if ((op == Array || op == Map) && level > MaxLevel)
        op = Null;

    switch (op) {
    case Integer:
        return QCborValue(qint64(input.u64()));
    case SmallInteger:
        return QCborValue(qint64(qint8(input.byte())));
    case Double:
        return QCborValue(std::bit_cast<double>(input.u64()));
    case Text:
        return QCborValue(QString::fromUtf8(padded(input, input.u16() % (2 * MaxTextSize))));
    case Bytes:
        return QCborValue(padded(input, input.u16() % (2 * MaxTextSize)));
    case True:
        return QCborValue(true);
    case False:
        return QCborValue(false);
    case Null:
        return QCborValue(nullptr);
    case Undefined:
        return QCborValue(QCborValue::Undefined);
    case Simple: {
        // 20 to 23 are false, true, null and undefined; 24 to 31 do not exist.
        const quint8 simple = input.byte();
        return QCborValue(QCborSimpleType(simple >= 20 && simple <= 31 ? simple + 12 : simple));
    }
    case Tagged: {
        const QCborTag tag{input.u64()};
        return QCborValue(tag, makeValue(input, level));
    }
    case Array: {
        QCborArray array;
        const int count = input.byte() % 8;
        for (int i = 0; i < count; ++i)
            array.append(makeValue(input, level + 1));
        return array;
    }
    case Map:
        return makeMap(input, level);
    case OpCount:
        break;
    }
    return {};
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    FuzzInput input(data, size);
    const quint16 type = input.u16();
    const QCborMap body = makeMap(input, 1);

    const QByteArray frame = encodeFrame(type, body);
    FUZZ_CHECK(frame.size() >= HeaderSize);
    const QByteArray header = QByteArray(Magic, 4) + littleEndian(type, 2) + littleEndian(0, 2) + littleEndian(frame.size() - HeaderSize, 4);
    FUZZ_CHECK(frame.first(HeaderSize) == header);

    FrameReader reader;
    reader.append(frame);
    Frame read;
    const FrameReader::Result result = reader.next(&read);
    if (conforms(body, 1) && frame.size() - HeaderSize <= qsizetype(MaxBodySize)) {
        FUZZ_CHECK(result == FrameReader::Result::Frame);
        FUZZ_CHECK(read.type == type);
        FUZZ_CHECK(read.flags == 0);
        FUZZ_CHECK(encodeFrame(read.type, read.body) == frame);
        FUZZ_CHECK(reader.next(&read) == FrameReader::Result::NeedMore);
        FUZZ_CHECK(!reader.hasPartial());
    } else {
        FUZZ_CHECK(result == FrameReader::Result::Error);
    }
    return 0;
}
