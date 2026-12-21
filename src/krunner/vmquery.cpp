/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "vmquery.h"

#include <QFile>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr qsizetype MinQueryLength = 3;
constexpr auto Keyword = "vm"_L1;
// __SO_ACCEPTCON in the Flags column of /proc/net/unix.
constexpr uint Listening = 0x10000;
}

QStringList VmQuery::vmNames(const QDir &store)
{
    QStringList names;
    const QStringList dirs = store.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &dir : dirs) {
        if (QFile::exists(store.filePath(dir) + u"/config.json"_s))
            names << dir;
    }
    return names;
}

QSet<QString> VmQuery::listeningSockets(QByteArrayView procNetUnix)
{
    // "Num: RefCount Protocol Flags Type St Inode Path": columns padded with
    // blanks, then the optional path after a single one, blanks included.
    QSet<QString> paths;
    qsizetype pos = 0;
    while (pos < procNetUnix.size()) {
        qsizetype end = procNetUnix.indexOf('\n', pos);
        if (end < 0)
            end = procNetUnix.size();
        const QByteArrayView line = procNetUnix.sliced(pos, end - pos);
        pos = end + 1;

        QByteArrayView flags;
        qsizetype i = 0;
        int column = 0;
        for (; column < 7; ++column) {
            while (i < line.size() && line[i] == ' ')
                ++i;
            const qsizetype start = i;
            while (i < line.size() && line[i] != ' ')
                ++i;
            if (i == start)
                break;
            if (column == 3)
                flags = line.sliced(start, i - start);
        }
        if (column < 7 || i + 1 >= line.size())
            continue;

        bool ok = false;
        const uint value = flags.toUInt(&ok, 16);
        const QByteArrayView path = line.sliced(i + 1);
        // Abstract sockets have no file; their names start with '@'.
        if (ok && (value & Listening) && path.front() != '@')
            paths.insert(QFile::decodeName(path.toByteArray()));
    }
    return paths;
}

QList<VmQuery::Hit> VmQuery::find(const QString &query, const QStringList &names)
{
    const QString term = query.trimmed();
    QList<Hit> hits;

    if (term.startsWith(Keyword, Qt::CaseInsensitive) && (term.size() == Keyword.size() || term.at(Keyword.size()).isSpace())) {
        const QString rest = term.mid(Keyword.size()).trimmed();
        for (const QString &name : names) {
            if (name.contains(rest, Qt::CaseInsensitive))
                hits.append({name, Fit::Listed});
        }
        return hits;
    }

    if (term.size() < MinQueryLength)
        return hits;
    for (const QString &name : names) {
        if (name.compare(term, Qt::CaseInsensitive) == 0)
            hits.append({name, Fit::Exact});
        else if (name.startsWith(term, Qt::CaseInsensitive))
            hits.append({name, Fit::Prefix});
        else if (name.contains(term, Qt::CaseInsensitive))
            hits.append({name, Fit::Infix});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) {
        return a.fit < b.fit;
    });
    return hits;
}
