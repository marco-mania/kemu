/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>

#include <EGL/egl.h>

// The DRM render node of the GPU the viewer draws with, such as
// "/dev/dri/renderD128". QEMU has to render on the same one: another GPU's
// buffers can rarely be imported. Empty if EGL does not name one, as with
// software rendering.
QString viewerRenderNode();

// The render node behind @p display. Exposed for the test.
QString renderNodeOf(EGLDisplay display);
