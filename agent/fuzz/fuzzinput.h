/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

// What every fuzz target uses, of the agent and of KEMU: the entry point,
// FUZZ_CHECK and a reader for the input.

#include <QByteArrayView>
#include <QtGlobal>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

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

    [[nodiscard]] bool atEnd() const
    {
        return m_data.isEmpty();
    }

private:
    QByteArrayView m_data;
};
