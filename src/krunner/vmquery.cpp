/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "vmquery.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <KLocalizedString>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr qsizetype MinQueryLength = 3;
constexpr auto Keyword = "vm"_L1;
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

QUuid VmQuery::vmUuid(const QString &configPath)
{
    QFile file(configPath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QUuid::fromString(QJsonDocument::fromJson(file.readAll()).object().value(u"uuid"_s).toString());
}

QUuid VmQuery::uuidArgument(QByteArrayView cmdline)
{
    bool next = false;
    qsizetype pos = 0;
    while (pos < cmdline.size()) {
        qsizetype end = cmdline.indexOf('\0', pos);
        if (end < 0)
            end = cmdline.size();
        const QByteArrayView arg = cmdline.sliced(pos, end - pos);
        pos = end + 1;
        if (next)
            return QUuid::fromString(QLatin1StringView(arg));
        next = arg == "-uuid" || arg == "--uuid";
    }
    return {};
}

QSet<QUuid> VmQuery::runningUuids(const QDir &proc, uint uid)
{
    QSet<QUuid> uuids;
    const QStringList entries = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        bool isPid = false;
        entry.toUInt(&isPid);
        if (!isPid || QFileInfo(proc.filePath(entry)).ownerId() != uid)
            continue;
        QFile cmdline(proc.filePath(entry) + u"/cmdline"_s);
        if (!cmdline.open(QIODevice::ReadOnly))
            continue;
        const QUuid uuid = uuidArgument(cmdline.readAll());
        if (!uuid.isNull())
            uuids.insert(uuid);
    }
    return uuids;
}

QString VmQuery::matchText(const QString &name, bool running)
{
    return running ? i18nc("@item KRunner match, %1 is the name of a running VM", "%1 (running)", name) : name;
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
