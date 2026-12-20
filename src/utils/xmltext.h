/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>
#include <QStringView>

namespace XmlText
{
/// @p text without the characters XML 1.0 forbids: control characters other
/// than tab, line feed and carriage return, U+FFFE, U+FFFF, and unpaired
/// surrogates. QXmlStreamWriter fails on them, and readers refuse them.
inline QString withoutForbidden(QStringView text)
{
    QString result;
    result.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const char16_t c = text[i].unicode();
        if (QChar::isHighSurrogate(c) && i + 1 < text.size() && QChar::isLowSurrogate(text[i + 1].unicode())) {
            result.append(text.sliced(i, 2));
            ++i;
        } else if (c == u'\t' || c == u'\n' || c == u'\r' || (c >= 0x20 && c <= 0xfffd && !QChar::isSurrogate(c))) {
            result.append(QChar(c));
        }
    }
    return result;
}
}
