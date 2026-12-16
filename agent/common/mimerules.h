/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QLatin1StringView>
#include <QStringList>

using namespace Qt::StringLiterals;

// Which clipboard types cross the port, and how (section 6.6). Qt Core only
// and shared with KEMU, so it must build with Qt 6.5.
namespace MimeRules
{
inline constexpr qsizetype MaxTypeSize = 255; // section 6.6
inline constexpr int MaxOfferTypes = 64; // section 6.3

inline constexpr auto Utf8Text = "text/plain;charset=utf-8"_L1;
inline constexpr auto PlainText = "text/plain"_L1;
inline constexpr auto Png = "image/png"_L1;
inline constexpr auto UriList = "text/uri-list"_L1;
inline constexpr auto PasswordHint = "x-kde-passwordManagerHint"_L1;

// A MIME type as the protocol carries it: printable ASCII, at most 255
// bytes, with a "/" - or KDE's password manager hint.
bool isWellFormed(const QString &type);
// Type and subtype in lower case, without parameters: what the rules
// compare, since applications may match types either way.
QString essence(const QString &type);
// Well formed, not private to an implementation, not a local file
// operation, and text/uri-list only as spelled above.
bool isShareable(const QString &type);
bool isImage(const QString &type);

// The types to offer for what the guest clipboard holds, in the source's
// order. UTF-8 text and PNG are added when the source has text or an image
// in other forms; the total stays within the protocol's limit.
QStringList outgoingTypes(const QStringList &formats, bool hasText, bool hasImage);

// text/uri-list with only http, https and mailto URIs. Others name local
// files (file:, KIO's desktop:/ or trash:/) or open with local credentials
// (sftp://, smb://); empty when nothing remains.
QByteArray shareableUris(const QByteArray &uriList);
}
