/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "kemuagentprotocol.h"

#include <QCborValue>

#include <algorithm>

namespace KemuAgentProtocol
{
// =============================================================================
// Layout
// =============================================================================

const DisplayOutput *Layout::outputForHead(uint head) const
{
    for (const DisplayOutput &output : outputs) {
        if (output.enabled && output.head == head && !output.geometry.isEmpty())
            return &output;
    }
    return nullptr;
}

namespace
{
std::optional<int> coordinate(const QCborMap &map, QLatin1StringView key)
{
    const auto value = Fields::integer(map, key);
    if (!value || *value < -MaxCoordinate || *value > MaxCoordinate)
        return std::nullopt;
    return int(*value);
}

std::optional<int> extent(const QCborMap &map, QLatin1StringView key)
{
    const auto value = Fields::uint(map, key);
    if (!value || *value > quint64(MaxCoordinate))
        return std::nullopt;
    return int(*value);
}
} // namespace

std::optional<Layout> parseLayout(const QCborMap &body)
{
    Layout layout;
    const auto generation = Fields::uint(body, "generation"_L1);
    const auto space = Fields::map(body, "space"_L1);
    const QCborValue list = body.value("outputs"_L1);
    if (!generation || !space || !list.isArray() || list.toArray().size() > MaxOutputs)
        return std::nullopt;

    const auto sx = coordinate(*space, "x"_L1);
    const auto sy = coordinate(*space, "y"_L1);
    const auto sw = extent(*space, "width"_L1);
    const auto sh = extent(*space, "height"_L1);
    if (!sx || !sy || !sw || !sh)
        return std::nullopt;
    layout.generation = *generation;
    layout.space = QRect(*sx, *sy, *sw, *sh);
    layout.source = Fields::text(body, "source"_L1).value_or(QString());

    static const QStringList transforms{u"normal"_s, u"90"_s, u"180"_s, u"270"_s, u"flipped"_s, u"flipped-90"_s, u"flipped-180"_s, u"flipped-270"_s};
    const QCborArray outputs = list.toArray();
    for (const QCborValue &value : outputs) {
        if (!value.isMap())
            return std::nullopt;
        const QCborMap entry = value.toMap();
        DisplayOutput output;
        const auto name = Fields::text(entry, "name"_L1);
        const auto enabled = Fields::boolean(entry, "enabled"_L1);
        if (!name || !enabled)
            return std::nullopt;
        output.name = *name;
        output.enabled = *enabled;
        if (const auto head = Fields::uint(entry, "head"_L1); head && *head < 64)
            output.head = uint(*head);
        if (output.enabled) {
            const auto x = coordinate(entry, "x"_L1);
            const auto y = coordinate(entry, "y"_L1);
            const auto w = extent(entry, "width"_L1);
            const auto h = extent(entry, "height"_L1);
            if (!x || !y || !w || !h)
                return std::nullopt;
            output.geometry = QRect(*x, *y, *w, *h);
        }
        if (const auto mode = Fields::map(entry, "mode"_L1)) {
            const auto w = extent(*mode, "width"_L1);
            const auto h = extent(*mode, "height"_L1);
            if (w && h)
                output.modeSize = QSize(*w, *h);
            output.refreshMilliHz = int(std::min<quint64>(Fields::uint(*mode, "refresh"_L1).value_or(0), 1000000));
        }
        if (const auto scale = Fields::number(entry, "scale"_L1); scale && *scale > 0.0 && *scale <= 16.0)
            output.scale = *scale;
        if (const auto transform = Fields::text(entry, "transform"_L1); transform && transforms.contains(*transform))
            output.transform = *transform;
        output.primary = Fields::boolean(entry, "primary"_L1).value_or(false);
        layout.outputs.append(output);
    }
    return layout;
}

// =============================================================================
// Graphics
// =============================================================================

std::optional<GuestGraphics> parseGraphicsInfo(const QCborMap &body)
{
    GuestGraphics graphics;
    if (body.contains("capsets"_L1) && !body.value("capsets"_L1).isNull()) {
        const auto ids = Fields::uintList(body, "capsets"_L1);
        if (!ids || ids->size() > MaxCapsets)
            return std::nullopt;
        QList<uint> capsets;
        for (const quint64 id : *ids) {
            if (id > MaxCapsetId)
                return std::nullopt;
            capsets.append(uint(id));
        }
        graphics.capsets = capsets;
    }
    if (body.contains("gl"_L1) && !body.value("gl"_L1).isNull()) {
        const auto gl = Fields::map(body, "gl"_L1);
        const auto renderer = gl ? Fields::text(*gl, "renderer"_L1) : std::nullopt;
        if (!renderer || renderer->isEmpty() || renderer->size() > MaxGraphicsTextSize)
            return std::nullopt;
        graphics.glRenderer = *renderer;
        graphics.glVendor = Fields::text(*gl, "vendor"_L1).value_or(QString()).left(MaxGraphicsTextSize);
        graphics.glVersion = Fields::text(*gl, "version"_L1).value_or(QString()).left(MaxGraphicsTextSize);
    }
    return graphics;
}
} // namespace KemuAgentProtocol
