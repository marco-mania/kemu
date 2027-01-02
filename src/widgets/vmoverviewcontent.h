/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDir>

#include <functional>

#include "utils/qemuimgprocess.h"
#include "widgets/vmoverview.h"

class GuestAgentClient;
class ImageDatabase;
class VirtualNetworkManager;
class VMConfig;
struct VmEntry;

/**
 * @brief Describes a VM for VmOverview, from its settings and its state.
 */
namespace VmOverviewContent
{
/// What the settings of the VM do not tell.
struct Context {
    /// Null if the VM is not in the list.
    const VmEntry *entry = nullptr;
    /// Null without one, such as while the VM is stopped.
    const GuestAgentClient *guestAgent = nullptr;
    const ImageDatabase &images;
    const VirtualNetworkManager *networks = nullptr;
    /// The facts about a disk image, from its path.
    std::function<QemuImgProcess::ImageInfo(const QString &)> diskInfo;
    QDir vmDir;
    qreal devicePixelRatio = 1;
};

[[nodiscard]] VmOverview::Content describe(const VMConfig &config, const Context &context);
}
