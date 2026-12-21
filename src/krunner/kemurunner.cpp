/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "kemurunner.h"

#include <KConfig>
#include <KConfigGroup>
#include <KIO/CommandLauncherJob>
#include <KLocalizedString>
#include <KRunner/QueryMatch>
#include <KRunner/RunnerContext>

#include "utils/vmstorepaths.h"
#include "vmquery.h"

#include <unistd.h>

using namespace Qt::StringLiterals;

namespace
{
// Read on every query: KEMU's settings may have changed since the last one.
QString storePath()
{
    const KConfig config(u"kemurc"_s, KConfig::NoGlobals);
    return VmStorePaths::storePath(config.group(u"General"_s).readEntry("VmBasePath", QString()), QDir::homePath());
}
}

KemuRunner::KemuRunner(QObject *parent, const KPluginMetaData &metaData)
    : KRunner::AbstractRunner(parent, metaData)
    , m_headless(u"headless"_s, u"media-playback-start"_s, i18n("Start without window"))
{
    // For the keyword "vm"; names need three characters (VmQuery::find()).
    setMinLetterCount(2);
    addSyntax(u":q:"_s, i18n("Finds KEMU's virtual machines whose name contains :q:."));
    addSyntax(u"vm :q:"_s, i18n("Lists KEMU's virtual machines, or those whose name contains :q:."));
}

void KemuRunner::match(KRunner::RunnerContext &context)
{
    const QDir store(storePath());
    const QList<VmQuery::Hit> hits = VmQuery::find(context.query(), VmQuery::vmNames(store));
    if (hits.isEmpty())
        return;

    const QSet<QUuid> runningUuids = VmQuery::runningUuids(QDir(u"/proc"_s), ::getuid());
    QList<KRunner::QueryMatch> matches;
    for (const VmQuery::Hit &hit : hits) {
        const QUuid uuid = VmQuery::vmUuid(store.filePath(hit.name) + u"/config.json"_s);
        const bool running = !uuid.isNull() && runningUuids.contains(uuid);

        KRunner::QueryMatch match(this);
        match.setId(hit.name);
        match.setData(hit.name);
        match.setText(VmQuery::matchText(hit.name, running));
        match.setSubtext(i18n("Virtual machine"));
        match.setIconName(u"org.kde.kemu"_s);
        switch (hit.fit) {
        case VmQuery::Fit::Exact:
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::Highest);
            match.setRelevance(1.0);
            break;
        case VmQuery::Fit::Prefix:
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::High);
            match.setRelevance(0.8);
            break;
        case VmQuery::Fit::Infix:
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::Moderate);
            match.setRelevance(0.6);
            break;
        case VmQuery::Fit::Listed:
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::High);
            match.setRelevance(0.5);
            break;
        }
        // A running VM's window opens either way.
        if (!running)
            match.setActions({m_headless});
        matches << match;
    }
    context.addMatches(matches);
}

void KemuRunner::run(const KRunner::RunnerContext &context, const KRunner::QueryMatch &match)
{
    Q_UNUSED(context)

    // A running KEMU takes the request over; else this one starts the VM.
    QStringList args{u"--start="_s + match.data().toString()};
    if (match.selectedAction() == m_headless)
        args << u"--headless"_s;
    auto *job = new KIO::CommandLauncherJob(QStringLiteral(KEMU_EXECUTABLE), args);
    job->setDesktopName(u"org.kde.kemu"_s);
    job->start();
}

K_PLUGIN_CLASS_WITH_JSON(KemuRunner, "kemurunner.json")

#include "kemurunner.moc"

#include "moc_kemurunner.cpp"
