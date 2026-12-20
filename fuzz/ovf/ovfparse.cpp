/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Fuzzes OvfParser with what an OVA brings (docs/fuzzing.md). Every input is
// read as a descriptor and as a manifest; its first bytes also give a
// quantity and units for quantityToBytes(), checked against arithmetic.

#include <QBuffer>
#include <QCryptographicHash>

#include <algorithm>
#include <limits>

#include "fuzzinput.h"
#include "utils/ovfparser.h"

namespace
{
constexpr qint64 Max = std::numeric_limits<qint64>::max();

bool isLowerHex(char16_t c)
{
    return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f');
}

// "aa:bb:cc:dd:ee:ff"
bool isCanonicalMac(const QString &mac)
{
    if (mac.size() != 17)
        return false;
    for (qsizetype i = 0; i < mac.size(); ++i) {
        if (i % 3 == 2 ? mac[i] != u':' : !isLowerHex(mac[i].unicode()))
            return false;
    }
    return true;
}

void checkDescriptor(QByteArrayView data)
{
    QByteArray bytes = data.toByteArray();
    QBuffer device(&bytes);
    device.open(QIODevice::ReadOnly);
    const std::optional<OvfDescriptor> ovf = OvfParser::parse(&device);
    if (!ovf)
        return;

    FUZZ_CHECK(ovf->virtualSystemCount >= 1);
    FUZZ_CHECK(ovf->name == ovf->name.simplified());
    FUZZ_CHECK(ovf->osDescription == ovf->osDescription.simplified());
    FUZZ_CHECK(ovf->annotation == ovf->annotation.trimmed());
    for (qsizetype i = 0; i < ovf->licenses.size(); ++i) {
        const QString &license = ovf->licenses.at(i);
        FUZZ_CHECK(!license.isEmpty() && license == license.trimmed());
        FUZZ_CHECK(ovf->licenses.indexOf(license, i + 1) == -1);
    }
    FUZZ_CHECK(ovf->memoryBytes >= 0);
    for (const OvfNetworkAdapter &adapter : ovf->networkAdapters)
        FUZZ_CHECK(adapter.macAddress.isEmpty() || isCanonicalMac(adapter.macAddress));
    for (const OvfDisk &disk : ovf->disks) {
        FUZZ_CHECK(disk.capacityBytes >= 0);
        // A blank disk has no file, so nothing to unpack.
        FUZZ_CHECK(!disk.isBlank() || (disk.compression.isEmpty() && disk.chunkSize == 0));
    }
}

void checkManifest(QByteArrayView data)
{
    QByteArray bytes = data.toByteArray();
    QBuffer device(&bytes);
    device.open(QIODevice::ReadOnly);
    const auto entries = OvfParser::parseManifest(&device);
    if (!entries)
        return;

    for (const OvfManifestEntry &entry : *entries) {
        FUZZ_CHECK(!entry.fileName.isEmpty());
        FUZZ_CHECK(entry.digest.size() == 2 * QCryptographicHash::hashLength(entry.algorithm));
        FUZZ_CHECK(std::all_of(entry.digest.cbegin(), entry.digest.cend(), [](char c) {
            return isLowerHex(uchar(c));
        }));
    }
}

// What quantityToBytes() must give for a unit of unit bytes, 0 for none.
qint64 times(qint64 quantity, qint64 unit)
{
    return quantity > 0 && unit > 0 && quantity <= Max / unit ? quantity * unit : 0;
}

// Decimal digits as a number, or -1 above limit.
qint64 decimal(QByteArrayView digits, qint64 limit)
{
    qint64 value = 0;
    for (const char c : digits) {
        const int digit = c - '0';
        if (value > (limit - digit) / 10)
            return -1;
        value = value * 10 + digit;
    }
    return value;
}

QByteArray digits(FuzzInput &input)
{
    QByteArray result(1 + input.byte() % 24, '0');
    for (char &c : result)
        c = char('0' + input.byte() % 10);
    return result;
}

void checkUnits(FuzzInput &input)
{
    const qint64 quantity = qint64(input.u64());
    const qint64 defaultUnit = qint64(input.u64());

    // Any units: the quantity scales the unit they stand for.
    const QString units = QString::fromUtf8(input.take(input.byte() % 32));
    const qint64 unit = OvfParser::quantityToBytes(1, units, defaultUnit);
    FUZZ_CHECK(unit >= 0);
    FUZZ_CHECK(OvfParser::quantityToBytes(quantity, units, defaultUnit) == times(quantity, unit));

    // The programmatic form, "byte * base^exponent", against arithmetic.
    // Bases 0 and 1 are left out: there, 0^0 and 1^65 are a matter of
    // policy, not of overflow.
    const quint8 shape = input.byte();
    const quint8 spaces = input.byte();
    const QByteArray base = digits(input);
    const QByteArray exponent = digits(input);
    const auto space = [spaces](int slot) {
        return QByteArray(spaces >> slot & 1, spaces & 0x80 ? '\t' : ' ');
    };
    static const char *const bytes[] = {"byte", "BYTE", "Byte", "bYtE"};

    QByteArray text = space(0) + bytes[shape >> 2 & 3] + space(1);
    qint64 expected = 1;
    if (shape & 1) {
        text += '*' + space(2) + base;
        const qint64 b = decimal(base, Max); // -1: overflows
        expected = std::max<qint64>(b, 0);
        if (shape & 2) {
            if (b == 0 || b == 1)
                return;
            text += space(3) + '^' + space(4) + exponent;
            // Above 64, any base from 2 on overflows.
            const qint64 e = decimal(exponent, 64);
            expected = b < 0 || e < 0 ? 0 : 1;
            for (qint64 i = 0; expected > 0 && i < e; ++i)
                expected = expected > Max / b ? 0 : expected * b;
        }
    }
    text += space(5);
    FUZZ_CHECK(OvfParser::quantityToBytes(quantity, QString::fromLatin1(text), defaultUnit) == times(quantity, expected));
}
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const QByteArrayView bytes(reinterpret_cast<const char *>(data), qsizetype(size));
    checkDescriptor(bytes);
    checkManifest(bytes);
    FuzzInput input(data, size);
    checkUnits(input);
    return 0;
}
