/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

// The wire format of the KEMU agent protocol, version 1
// (docs/kemu-agent-protocol.md): constants, message types, framing and typed
// access to message fields, for both ends of the protocol.
// Qt Core only and shared with KEMU, so it must build with Qt 6.5.

#include <QByteArray>
#include <QCborArray>
#include <QCborMap>
#include <QLatin1StringView>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

using namespace Qt::StringLiterals;

namespace KemuAgentProtocol
{
inline constexpr int Version = 1;

inline constexpr char Magic[4] = {'K', 'E', 'M', 'U'};
inline constexpr qsizetype HeaderSize = 12;
inline constexpr quint32 MaxBodySize = 1024 * 1024; // section 4.1
inline constexpr quint32 MaxHandshakeBodySize = 4096; // section 5.3
inline constexpr int MaxNesting = 8; // section 4.2
inline constexpr qsizetype MaxTextSize = 4096; // section 4.2
inline constexpr qsizetype MaxChunkSize = 256 * 1024; // section 6.5
inline constexpr int MaxOutputs = 16; // section 7.1
inline constexpr int MaxCapsets = 64; // section 7.5
inline constexpr quint64 MaxCapsetId = 63; // section 7.5
inline constexpr qsizetype MaxGraphicsTextSize = 255; // section 7.5
inline constexpr int MaxCoordinate = 32768; // section 10.1
inline constexpr qsizetype NonceSize = 16;
inline constexpr quint64 DefaultMaxTransfer = 64ull * 1024 * 1024;

inline constexpr auto PortName = "org.kde.kemu.agent.0"_L1;

enum MessageType : quint16 {
    Hello = 0x0001,
    Welcome = 0x0002,
    HelloRequest = 0x0003,
    Ping = 0x0004,
    Pong = 0x0005,
    Goodbye = 0x0006,
    Error = 0x0007,
    Policy = 0x0010,

    ClipboardOffer = 0x0100,
    ClipboardRelease = 0x0101,
    ClipboardRequest = 0x0102,
    ClipboardData = 0x0103,
    ClipboardFail = 0x0104,
    ClipboardCancel = 0x0105,
    ClipboardFileList = 0x0110,
    ClipboardFileEntries = 0x0111,
    ClipboardFileRead = 0x0112,
    ClipboardFileData = 0x0113,

    DisplayLayout = 0x0200,
    DisplayLayoutQuery = 0x0201,
    GraphicsInfo = 0x0210,
};

QLatin1StringView messageName(quint16 type);

namespace Capability
{
inline constexpr auto Clipboard = "clipboard"_L1;
inline constexpr auto ClipboardPrimary = "clipboard.primary"_L1;
inline constexpr auto ClipboardFiles = "clipboard.files"_L1;
inline constexpr auto DisplayLayout = "display.layout"_L1;
inline constexpr auto DisplayGraphics = "display.graphics"_L1;
}

// Selection values on the wire (section 6.1).
enum class Selection : quint8 {
    Clipboard = 0,
    Primary = 1,
};
inline constexpr int SelectionCount = 2;

// CLIPBOARD_FAIL reasons and ERROR codes (appendix C).
namespace Reason
{
inline constexpr auto Stale = "stale"_L1;
inline constexpr auto NotOffered = "not-offered"_L1;
inline constexpr auto TooLarge = "too-large"_L1;
inline constexpr auto Unavailable = "unavailable"_L1;
inline constexpr auto Denied = "denied"_L1;
inline constexpr auto Busy = "busy"_L1;
inline constexpr auto Changed = "changed"_L1;

inline constexpr auto UnsupportedVersion = "unsupported-version"_L1;
inline constexpr auto BadMessage = "bad-message"_L1;
inline constexpr auto Internal = "internal"_L1;
}

struct Frame {
    quint16 type = 0;
    quint16 flags = 0;
    QCborMap body;
};

// One frame on the wire: header and CBOR body (section 4).
QByteArray encodeFrame(quint16 type, const QCborMap &body = {});

// Checks a body against section 4.2 and decodes it. Empty means an empty map.
std::optional<QCborMap> decodeBody(QByteArrayView body, QString *error = nullptr);

/**
 * Splits the byte stream from the port into frames.
 *
 * In normal mode every byte belongs to a frame; anything else is a framing
 * error. In scan mode the reader looks for the magic, considers only the
 * handshake types it was given and hands each complete candidate to a
 * filter; what the filter rejects is skipped one byte at a time (5.3).
 */
class FrameReader
{
public:
    enum class Result {
        Frame,
        NeedMore,
        Error,
    };
    using Filter = std::function<bool(const Frame &)>;

    void append(QByteArrayView data);
    Result next(Frame *frame, QString *error = nullptr);

    void startScan(QList<quint16> types, Filter filter);
    void stopScan();
    [[nodiscard]] bool isScanning() const
    {
        return m_scanning;
    }

    // Bytes received that do not form a complete frame yet.
    [[nodiscard]] bool hasPartial() const
    {
        return m_pos < m_buffer.size();
    }
    // A partial frame got no further byte in time: scan mode gives up on
    // the candidate, normal mode drops everything.
    void expirePartial();
    void clear();

private:
    Result nextNormal(Frame *frame, QString *error);
    Result nextScan(Frame *frame);
    void compact();

    QByteArray m_buffer;
    qsizetype m_pos = 0;
    bool m_scanning = false;
    QList<quint16> m_scanTypes;
    Filter m_filter;
};

// Typed access to message fields. Missing, null and mistyped fields all
// give std::nullopt (section 4.2).
namespace Fields
{
std::optional<quint64> toUInt(const QCborValue &value);
std::optional<quint64> uint(const QCborMap &map, QLatin1StringView key);
std::optional<qint64> integer(const QCborMap &map, QLatin1StringView key);
// An integer or a floating-point number.
std::optional<double> number(const QCborMap &map, QLatin1StringView key);
std::optional<bool> boolean(const QCborMap &map, QLatin1StringView key);
std::optional<QString> text(const QCborMap &map, QLatin1StringView key);
std::optional<QByteArray> bytes(const QCborMap &map, QLatin1StringView key);
std::optional<QCborMap> map(const QCborMap &map, QLatin1StringView key);
// An array whose elements are all text strings.
std::optional<QStringList> textList(const QCborMap &map, QLatin1StringView key);
std::optional<QList<quint64>> uintList(const QCborMap &map, QLatin1StringView key);
}
}
