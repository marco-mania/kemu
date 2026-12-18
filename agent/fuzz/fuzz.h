/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

// What the fuzz targets share: their entry point, a reader for the input and
// the rules of section 4.2, written from the specification rather than from
// the validator they check.

#include <QByteArrayView>
#include <QCborArray>
#include <QCborMap>
#include <QCborStreamReader>
#include <QCborValue>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "wireformat.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

[[noreturn]] inline void fuzzCheckFailed(const char *condition, const char *file, int line)
{
    std::fprintf(stderr, "%s:%d: check failed: %s\n", file, line, condition);
    std::abort();
}

// Like assert(), but also in release builds.
#define FUZZ_CHECK(condition) ((condition) ? void() : fuzzCheckFailed(#condition, __FILE__, __LINE__))

/// Takes the fuzzer's bytes from the front; past the end it gives zeros.
class FuzzInput
{
public:
    FuzzInput(const uint8_t *data, size_t size)
        : m_data(reinterpret_cast<const char *>(data), qsizetype(size))
    {
    }

    QByteArrayView take(qsizetype count)
    {
        const QByteArrayView taken = m_data.first(std::clamp<qsizetype>(count, 0, m_data.size()));
        m_data = m_data.sliced(taken.size());
        return taken;
    }

    quint8 byte()
    {
        const QByteArrayView taken = take(1);
        return taken.isEmpty() ? 0 : quint8(taken[0]);
    }

    quint16 u16()
    {
        return quint16(byte() | byte() << 8);
    }

    quint64 u64()
    {
        quint64 value = 0;
        for (int i = 0; i < 8; ++i)
            value |= quint64(byte()) << (8 * i);
        return value;
    }

    QByteArrayView rest()
    {
        return take(m_data.size());
    }

private:
    QByteArrayView m_data;
};

/// Whether value may appear in a body by section 4.2. level counts the
/// containers down to and including value; the body itself is level 1.
inline bool conforms(const QCborValue &value, int level)
{
    using namespace KemuAgentProtocol;
    switch (value.type()) {
    case QCborValue::Integer:
    case QCborValue::Double:
    case QCborValue::False:
    case QCborValue::True:
    case QCborValue::Null:
    case QCborValue::ByteArray:
        return true;
    case QCborValue::String:
        return value.toString().toUtf8().size() <= MaxTextSize;
    case QCborValue::Array: {
        if (level > MaxNesting)
            return false;
        const QCborArray array = value.toArray();
        return std::all_of(array.cbegin(), array.cend(), [&](const QCborValue &element) {
            return conforms(element, level + 1);
        });
    }
    case QCborValue::Map: {
        if (level > MaxNesting)
            return false;
        const QCborMap map = value.toMap();
        QSet<QString> keys;
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            if (!it.key().isString() || !conforms(it.key(), level + 1) || !conforms(it.value(), level + 1))
                return false;
            const QString key = it.key().toString();
            if (keys.contains(key))
                return false;
            keys.insert(key);
        }
        return true;
    }
    default: // undefined, other simple values, tags and what Qt makes of tags
        return false;
    }
}

/// Whether value holds what the CBOR item at the reader's position says, for
/// an item decodeBody() accepted. Section 4.2 allows no integers beyond
/// 64-bit signed, which QCborValue cannot hold.
inline bool faithful(QCborStreamReader &reader, const QCborValue &value)
{
    constexpr quint64 Int64Max = quint64(std::numeric_limits<qint64>::max());
    const auto sameDouble = [](double a, double b) {
        return a == b || (std::isnan(a) && std::isnan(b));
    };
    switch (reader.type()) {
    case QCborStreamReader::UnsignedInteger: {
        const quint64 n = reader.toUnsignedInteger();
        reader.next();
        return n <= Int64Max && value.isInteger() && quint64(value.toInteger()) == n;
    }
    case QCborStreamReader::NegativeInteger: {
        // The item is -1 - n; Qt gives n + 1, which wraps for the largest n.
        const quint64 n = quint64(reader.toNegativeInteger()) - 1;
        reader.next();
        return n <= Int64Max && value.isInteger() && value.toInteger() == -1 - qint64(n);
    }
    case QCborStreamReader::Float16: {
        const double d = double(float(reader.toFloat16()));
        reader.next();
        return value.isDouble() && sameDouble(value.toDouble(), d);
    }
    case QCborStreamReader::Float: {
        const double d = double(reader.toFloat());
        reader.next();
        return value.isDouble() && sameDouble(value.toDouble(), d);
    }
    case QCborStreamReader::Double: {
        const double d = reader.toDouble();
        reader.next();
        return value.isDouble() && sameDouble(value.toDouble(), d);
    }
    case QCborStreamReader::SimpleType: {
        const bool same = (reader.isFalse() && value.isFalse()) || (reader.isTrue() && value.isTrue()) || (reader.isNull() && value.isNull());
        reader.next();
        return same;
    }
    case QCborStreamReader::String: {
        QString text;
        auto chunk = reader.readString();
        for (; chunk.status == QCborStreamReader::Ok; chunk = reader.readString())
            text += chunk.data;
        return chunk.status == QCborStreamReader::EndOfString && value.isString() && value.toString() == text;
    }
    case QCborStreamReader::ByteArray: {
        QByteArray bytes;
        auto chunk = reader.readByteArray();
        for (; chunk.status == QCborStreamReader::Ok; chunk = reader.readByteArray())
            bytes += chunk.data;
        return chunk.status == QCborStreamReader::EndOfString && value.isByteArray() && value.toByteArray() == bytes;
    }
    case QCborStreamReader::Array: {
        if (!value.isArray() || !reader.enterContainer())
            return false;
        const QCborArray array = value.toArray();
        qsizetype i = 0;
        for (; reader.hasNext(); ++i) {
            if (i >= array.size() || !faithful(reader, array.at(i)))
                return false;
        }
        return i == array.size() && reader.leaveContainer();
    }
    case QCborStreamReader::Map: {
        if (!value.isMap() || !reader.enterContainer())
            return false;
        const QCborMap map = value.toMap();
        auto it = map.cbegin();
        for (; reader.hasNext(); ++it) {
            if (it == map.cend() || !faithful(reader, it.key()) || !faithful(reader, it.value()))
                return false;
        }
        return it == map.cend() && reader.leaveContainer();
    }
    default:
        return false;
    }
}

/// The body as encodeFrame() puts it on the wire.
inline QByteArray encodeBody(const QCborMap &map)
{
    return KemuAgentProtocol::encodeFrame(0, map).sliced(KemuAgentProtocol::HeaderSize);
}

namespace RoundTrip
{
// How the roundtrip target builds a value from its input. The body is a map:
// a byte of count, then per entry a byte that makes the key text unless it
// is a multiple of 8 (then a byte of length and the text, padded with 'a';
// otherwise any value), then the value.
enum Op : quint8 {
    Integer, // 8 bytes, little-endian
    SmallInteger, // 1 byte, signed
    Double, // 8 bytes of IEEE 754 bits
    Text, // 2 bytes of length, then the bytes, padded with 'a'
    Bytes, // 2 bytes of length, then the bytes, padded with 'a'
    True,
    False,
    Null,
    Undefined,
    Simple, // 1 byte
    Tagged, // 8 bytes of tag, then a value
    Array, // 1 byte of count, then the elements
    Map, // the map as above
    OpCount,
};
}
