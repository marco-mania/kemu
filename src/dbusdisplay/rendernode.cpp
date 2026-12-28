// SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dbusdisplay/rendernode.h"

#include <QFile>
#include <QOpenGLContext>

#include <EGL/eglext.h>

QString renderNodeOf(EGLDisplay display)
{
    const auto queryDisplay = reinterpret_cast<PFNEGLQUERYDISPLAYATTRIBEXTPROC>(eglGetProcAddress("eglQueryDisplayAttribEXT"));
    const auto queryDevice = reinterpret_cast<PFNEGLQUERYDEVICESTRINGEXTPROC>(eglGetProcAddress("eglQueryDeviceStringEXT"));
    EGLAttrib device = 0;
    if (display == EGL_NO_DISPLAY || !queryDisplay || !queryDevice || !queryDisplay(display, EGL_DEVICE_EXT, &device) || !device)
        return {};

    const auto deviceString = [&](EGLint name) {
        return QByteArray(queryDevice(reinterpret_cast<EGLDeviceEXT>(device), name));
    };
    if (!deviceString(EGL_EXTENSIONS).split(' ').contains(QByteArrayLiteral("EGL_EXT_device_drm_render_node")))
        return {};
    return QFile::decodeName(deviceString(EGL_DRM_RENDER_NODE_FILE_EXT));
}

QString viewerRenderNode()
{
    // Any context has the display that those of the viewer windows get.
    QOpenGLContext context;
    if (!context.create())
        return {};
    const auto *egl = context.nativeInterface<QNativeInterface::QEGLContext>();
    return egl ? renderNodeOf(egl->display()) : QString();
}
