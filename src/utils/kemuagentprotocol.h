/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QList>
#include <QRect>
#include <QSize>
#include <QString>

#include <optional>

#include "wireformat.h"

/**
 * The messages of the KEMU agent protocol (docs/kemu-agent-protocol.md) that
 * only KEMU reads, on top of the wire format it shares with kemu-agent.
 */
namespace KemuAgentProtocol
{
// DISPLAY_LAYOUT (section 7.1). Named apart from the message type.
struct DisplayOutput {
    QString name;
    std::optional<uint> head;
    bool enabled = true;
    QRect geometry; // global coordinates of the guest
    QSize modeSize; // pixels
    int refreshMilliHz = 0;
    double scale = 1.0;
    QString transform = u"normal"_s;
    bool primary = false;

    bool operator==(const DisplayOutput &) const = default;
};

struct Layout {
    quint64 generation = 0;
    QRect space; // where the guest maps absolute pointer devices
    QList<DisplayOutput> outputs;
    QString source;

    bool operator==(const Layout &) const = default;
    // The enabled output on this head, if the agent could tell.
    [[nodiscard]] const DisplayOutput *outputForHead(uint head) const;
};

// Refuses layouts outside the limits of sections 7.1 and 10.1.
std::optional<Layout> parseLayout(const QCborMap &body);

// GRAPHICS_INFO (section 7.5). Named apart from the message type.
struct GuestGraphics {
    // Capability sets of the virtio-gpu device (VIRTIO_GPU_CAPSET_*), as the
    // guest kernel lists them; unset when the agent cannot tell.
    std::optional<QList<uint>> capsets;
    // Of an OpenGL context in the guest; empty when the agent could not
    // make one.
    QString glRenderer;
    QString glVendor;
    QString glVersion;

    bool operator==(const GuestGraphics &) const = default;
    [[nodiscard]] bool hasCapset(uint id) const
    {
        return capsets && capsets->contains(id);
    }
};

// VIRTIO_GPU_CAPSET_* values that GuestGraphics::capsets may hold.
namespace Capset
{
inline constexpr uint Virgl = 1;
inline constexpr uint Virgl2 = 2;
inline constexpr uint Venus = 4;
inline constexpr uint Drm = 6; // DRM native context
}

// Refuses reports outside the limits of section 7.5.
std::optional<GuestGraphics> parseGraphicsInfo(const QCborMap &body);
}
