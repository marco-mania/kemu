/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <KRunner/AbstractRunner>
#include <KRunner/Action>

// Finds KEMU's VMs by name and starts or opens them with kemu --start.
class KemuRunner : public KRunner::AbstractRunner
{
    Q_OBJECT

public:
    KemuRunner(QObject *parent, const KPluginMetaData &metaData);

    void match(KRunner::RunnerContext &context) override;
    void run(const KRunner::RunnerContext &context, const KRunner::QueryMatch &match) override;

private:
    const KRunner::Action m_headless;
};
