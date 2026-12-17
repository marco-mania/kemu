/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// FrameReader on an arbitrary stream, in normal or scan mode. The stream must
// give the same frames and the same end state whether it arrives at once or
// in chunks. A third pass gives up on partial frames in between and checks
// only what each frame must satisfy.
//
// Input: mode, chunk count, chunk sizes, 8 bytes of expiry bits, repeat
// count, then the stream, which is repeated so that short inputs reach the
// reader's compaction at 64 KiB.

#include "fuzz.h"

#include <QList>

using namespace KemuAgentProtocol;
using namespace Qt::StringLiterals;

namespace
{

constexpr quint16 ScanCandidates[] = {Hello, Welcome, HelloRequest, Ping};
const QByteArray Nonce("0123456789abcdef");

enum class Filter {
    AcceptAll,
    MatchNonce,
    RejectAll,
};

struct Setup {
    bool scan = false;
    QList<quint16> scanTypes;
    Filter filter = Filter::AcceptAll;
    QList<qsizetype> chunks;
    quint64 expiry = 0; // bit i: expire a partial frame after chunk i
};

struct Outcome {
    QList<QByteArray> frames;
    FrameReader::Result last = FrameReader::Result::NeedMore;
    QString error;
    bool scanning = false;
    bool partial = false;

    bool operator==(const Outcome &) const = default;
};

Setup readSetup(FuzzInput &input)
{
    Setup setup;
    const quint8 mode = input.byte();
    setup.scan = mode & 1;
    for (int i = 0; i < 4; ++i) {
        if (mode & (2 << i))
            setup.scanTypes << ScanCandidates[i];
    }
    setup.filter = Filter((mode >> 5) % 3);
    const int count = 1 + input.byte() % 8;
    for (int i = 0; i < count; ++i) {
        const quint8 size = input.byte();
        setup.chunks << (size < 192 ? 1 + size : (size - 191) * 1024);
    }
    setup.expiry = input.u64();
    return setup;
}

bool accepts(const Setup &setup, const Frame &frame)
{
    switch (setup.filter) {
    case Filter::AcceptAll:
        return true;
    case Filter::MatchNonce:
        return Fields::bytes(frame.body, "nonce"_L1) == Nonce;
    case Filter::RejectAll:
        break;
    }
    return false;
}

QByteArray record(const Frame &frame)
{
    QByteArray header(4, Qt::Uninitialized);
    qToLittleEndian<quint16>(frame.type, header.data());
    qToLittleEndian<quint16>(frame.flags, header.data() + 2);
    return header + encodeBody(frame.body);
}

enum class Pass {
    Whole,
    Chunked,
    Expiring,
};

Outcome read(const Setup &setup, const QByteArray &stream, Pass pass)
{
    FrameReader reader;
    if (setup.scan) {
        reader.startScan(setup.scanTypes, [&](const Frame &frame) {
            return accepts(setup, frame);
        });
    }

    Outcome outcome;
    qsizetype pos = 0;
    for (int chunk = 0; pos < stream.size(); ++chunk) {
        const qsizetype size = pass == Pass::Whole ? stream.size() : setup.chunks[chunk % setup.chunks.size()];
        const qsizetype taken = std::min(size, stream.size() - pos);
        reader.append(QByteArrayView(stream).sliced(pos, taken));
        pos += taken;

        for (;;) {
            const bool scanning = reader.isScanning();
            Frame frame;
            outcome.last = reader.next(&frame, &outcome.error);
            if (outcome.last != FrameReader::Result::Frame)
                break;
            FUZZ_CHECK(conforms(frame.body, 1));
            if (scanning) {
                FUZZ_CHECK(setup.scanTypes.contains(frame.type));
                FUZZ_CHECK(accepts(setup, frame));
                FUZZ_CHECK(encodeBody(frame.body).size() <= qsizetype(MaxHandshakeBodySize));
                FUZZ_CHECK(!reader.isScanning());
            }
            outcome.frames << record(frame);
        }
        if (outcome.last == FrameReader::Result::Error) {
            FUZZ_CHECK(!reader.isScanning()); // scanning skips what it cannot use
            break;
        }
        if (pass == Pass::Expiring && (setup.expiry >> (chunk % 64)) & 1 && reader.hasPartial())
            reader.expirePartial();
    }
    outcome.scanning = reader.isScanning();
    outcome.partial = reader.hasPartial();
    return outcome;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    FuzzInput input(data, size);
    const Setup setup = readSetup(input);
    const int repeat = 1 + input.byte() % 64;
    const QByteArray stream = input.rest().toByteArray().repeated(repeat);

    const Outcome whole = read(setup, stream, Pass::Whole);
    const Outcome chunked = read(setup, stream, Pass::Chunked);
    if (!(whole == chunked)) {
        std::fprintf(stderr,
                     "whole: %lld frames, result %d, scanning %d, partial %d, error '%s'\n"
                     "chunked: %lld frames, result %d, scanning %d, partial %d, error '%s'\n",
                     qlonglong(whole.frames.size()),
                     int(whole.last),
                     whole.scanning,
                     whole.partial,
                     qPrintable(whole.error),
                     qlonglong(chunked.frames.size()),
                     int(chunked.last),
                     chunked.scanning,
                     chunked.partial,
                     qPrintable(chunked.error));
        FUZZ_CHECK(whole == chunked);
    }
    read(setup, stream, Pass::Expiring);
    return 0;
}
