/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// decodeBody() on arbitrary bytes: what it accepts conforms to section 4.2,
// holds the values the bytes say, encodes and decodes again to the same
// body, and reads through Fields as its types allow.

#include "fuzz.h"

using namespace KemuAgentProtocol;

namespace
{

// Each accessor gives a value exactly when the field has its type (fuzz.h,
// wireformat.h), in every map of the body.
void checkFields(const QCborMap &map)
{
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        if (!it.key().isString())
            continue;
        const QString key = it.key().toString();
        const QCborValue value = map.value(key); // the first of repeated keys
        const auto isUInt = [](const QCborValue &v) {
            return v.isInteger() && v.toInteger() >= 0;
        };
        const auto isText = [](const QCborValue &v) {
            return v.isString();
        };
        const auto allOf = [&](const auto &pred) {
            if (!value.isArray())
                return false;
            const QCborArray array = value.toArray();
            return std::all_of(array.cbegin(), array.cend(), pred);
        };
        // Fields looks up by Latin-1 name; ASCII keys are the same in both.
        const QByteArray latin1 = key.toLatin1();
        if (latin1 != key.toUtf8())
            continue;
        const QLatin1StringView name(latin1);

        FUZZ_CHECK(Fields::uint(map, name).has_value() == isUInt(value));
        FUZZ_CHECK(Fields::integer(map, name).has_value() == value.isInteger());
        FUZZ_CHECK(Fields::number(map, name).has_value() == (value.isInteger() || value.isDouble()));
        FUZZ_CHECK(Fields::boolean(map, name).has_value() == value.isBool());
        FUZZ_CHECK(Fields::text(map, name).has_value() == value.isString());
        FUZZ_CHECK(Fields::bytes(map, name).has_value() == value.isByteArray());
        FUZZ_CHECK(Fields::map(map, name).has_value() == value.isMap());
        FUZZ_CHECK(Fields::textList(map, name).has_value() == allOf(isText));
        FUZZ_CHECK(Fields::uintList(map, name).has_value() == allOf(isUInt));
        if (value.isMap())
            checkFields(value.toMap());
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const QByteArrayView body(reinterpret_cast<const char *>(data), qsizetype(size));
    QString error;
    const std::optional<QCborMap> map = decodeBody(body, &error);
    if (!map) {
        FUZZ_CHECK(!error.isEmpty());
        return 0;
    }

    FUZZ_CHECK(conforms(*map, 1));
    QCborStreamReader reader(body.constData(), body.size());
    FUZZ_CHECK(body.isEmpty() || faithful(reader, *map));
    checkFields(*map);
    const QByteArray encoded = encodeBody(*map);
    const std::optional<QCborMap> again = decodeBody(encoded);
    FUZZ_CHECK(again.has_value());
    FUZZ_CHECK(encodeBody(*again) == encoded);
    return 0;
}
