// SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QFile>
#include <QTest>

#include "dbusdisplay/rendernode.h"

#include <EGL/eglext.h>

class RenderNodeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void noDisplay()
    {
        QCOMPARE(renderNodeOf(EGL_NO_DISPLAY), QString());
    }

    // Asks for a display on each EGL device of this machine: its GPUs, and
    // Mesa's software renderer, which has no render node.
    void everyDevice()
    {
        const auto queryDevices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC>(eglGetProcAddress("eglQueryDevicesEXT"));
        const auto queryDevice = reinterpret_cast<PFNEGLQUERYDEVICESTRINGEXTPROC>(eglGetProcAddress("eglQueryDeviceStringEXT"));
        EGLDeviceEXT devices[16];
        EGLint count = 0;
        if (!queryDevices || !queryDevice || !queryDevices(16, devices, &count) || count == 0)
            QSKIP("EGL lists no devices");

        for (EGLint i = 0; i < count; ++i) {
            const EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
            if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr))
                continue;
            const QString node = renderNodeOf(display);
            const bool named = QByteArray(queryDevice(devices[i], EGL_EXTENSIONS)).contains("EGL_EXT_device_drm_render_node");
            QCOMPARE(node, named ? QString::fromLocal8Bit(queryDevice(devices[i], EGL_DRM_RENDER_NODE_FILE_EXT)) : QString());
            QVERIFY2(node.isEmpty() || QFile::exists(node), qPrintable(node));
            eglTerminate(display);
            qInfo() << "device" << i << "node" << node;
        }
    }
};

QTEST_GUILESS_MAIN(RenderNodeTest)

#include "rendernodetest.moc"
