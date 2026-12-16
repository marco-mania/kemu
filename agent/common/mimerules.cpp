/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mimerules.h"

namespace MimeRules
{
bool isWellFormed(const QString &type)
{
    if (type.isEmpty() || type.size() > MaxTypeSize)
        return false;
    for (const QChar c : type) {
        if (c.unicode() < 0x20 || c.unicode() > 0x7e)
            return false;
    }
    return type.contains(u'/') || type == PasswordHint;
}

QString essence(const QString &type)
{
    return type.section(u';', 0, 0).trimmed().toLower();
}

bool isShareable(const QString &type)
{
    if (!isWellFormed(type))
        return false;
    const QString base = essence(type);
    // Private to an implementation: ours, and Qt's internal image type.
    if (base.startsWith("application/x-kemu-"_L1) || base.startsWith("application/x-qt-"_L1))
        return false;
    // Other spellings would pass by the URI rules.
    if (base == UriList && type != UriList)
        return false;
    // Local file operations
    static const QStringList fileOperations{
        u"x-special/gnome-copied-files"_s,
        u"application/x-kde-cutselection"_s,
        u"application/vnd.portal.files"_s,
        u"application/vnd.portal.filetransfer"_s,
        // KDE's URL list holds local URLs too, as file: or as KIO's
        // desktop:/ and trash:/. What is safe on the other side,
        // text/uri-list carries as well.
        u"application/x-kde4-urilist"_s,
    };
    return !fileOperations.contains(base);
}

bool isImage(const QString &type)
{
    return essence(type).startsWith("image/"_L1);
}

QStringList outgoingTypes(const QStringList &formats, bool hasText, bool hasImage)
{
    QStringList types;
    for (const QString &format : formats) {
        if (isShareable(format) && !types.contains(format))
            types.append(format);
    }

    if (hasText && !types.contains(Utf8Text)) {
        const qsizetype plain = types.indexOf(PlainText);
        types.insert(plain >= 0 ? plain : types.size(), QString(Utf8Text));
    }
    if (hasImage && !types.contains(Png)) {
        qsizetype firstImage = -1;
        for (qsizetype i = 0; i < types.size() && firstImage < 0; ++i) {
            if (isImage(types.at(i)))
                firstImage = i;
        }
        types.insert(firstImage >= 0 ? firstImage : types.size(), QString(Png));
    }

    if (types.size() > MaxOfferTypes) {
        // Cut the tail, but keep the two every receiver understands.
        QStringList kept = types.mid(0, MaxOfferTypes);
        for (const auto essential : {Utf8Text, Png}) {
            if (!types.contains(essential) || kept.contains(essential))
                continue;
            for (qsizetype i = kept.size() - 1; i >= 0; --i) {
                if (kept.at(i) != Utf8Text && kept.at(i) != Png) {
                    kept[i] = QString(essential);
                    break;
                }
            }
        }
        types = kept;
    }
    return types;
}

static bool isShareableUri(const QByteArray &uri)
{
    const qsizetype colon = uri.indexOf(':');
    if (colon <= 0)
        return false;
    const QByteArray scheme = uri.left(colon).toLower();
    return scheme == "http" || scheme == "https" || scheme == "mailto";
}

QByteArray shareableUris(const QByteArray &uriList)
{
    QByteArray result;
    const QList<QByteArray> lines = uriList.split('\n');
    for (const QByteArray &line : lines) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        if (trimmed.startsWith('#') || isShareableUri(trimmed)) {
            result += trimmed;
            result += "\r\n";
        }
    }
    // Comments alone carry nothing.
    bool anyUri = false;
    for (const QByteArray &line : result.split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (!trimmed.isEmpty() && !trimmed.startsWith('#'))
            anyUri = true;
    }
    return anyUri ? result : QByteArray();
}
}
