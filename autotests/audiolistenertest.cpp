/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QCoreApplication>
#include <QTest>
#include <QThread>

#pragma push_macro("signals")
#undef signals
#include <gio/gio.h>
#pragma pop_macro("signals")

#include <future>

#include "dbusdisplay/audioinlistener.h"
#include "dbusdisplay/audiolistener.h"

using namespace Qt::StringLiterals;

namespace
{
// QEMU's end of a listener's socket: the server side of the handshake that
// connectListener() runs as client.
std::future<GDBusConnection *> acceptListener(int fd)
{
    return std::async(std::launch::async, [fd]() -> GDBusConnection * {
        GError *error = nullptr;
        GSocket *socket = g_socket_new_from_fd(fd, &error);
        if (!socket)
            return nullptr;
        GSocketConnection *stream = g_socket_connection_factory_create_connection(socket);
        g_object_unref(socket);
        gchar *guid = g_dbus_generate_guid();
        GDBusConnection *conn = g_dbus_connection_new_sync(G_IO_STREAM(stream), guid, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_SERVER, nullptr, nullptr, &error);
        g_free(guid);
        g_object_unref(stream);
        g_clear_error(&error);
        return conn;
    });
}
} // namespace

class AudioListenerTest : public QObject
{
    Q_OBJECT

private:
    template<typename Listener>
    void reportsLostConnectionOnTheGuiThread()
    {
        Listener listener;
        const int qemuFd = listener.createSocketPair();
        QVERIFY(qemuFd >= 0);
        auto qemu = acceptListener(qemuFd);
        QVERIFY(listener.connectListener());
        GDBusConnection *qemuConn = qemu.get();
        QVERIFY(qemuConn);

        QThread *emittedOn = nullptr;
        int lost = 0;
        connect(&listener, &Listener::connectionLost, this, [&] {
            emittedOn = QThread::currentThread();
            ++lost;
        });
        g_dbus_connection_close_sync(qemuConn, nullptr, nullptr);
        g_object_unref(qemuConn);

        QTRY_COMPARE(lost, 1);
        QCOMPARE(emittedOn, QThread::currentThread());
    }

    // The worker emits on its thread; once the listener is gone, nothing may
    // arrive for it.
    template<typename Listener>
    void deletedBeforeTheLossArrives()
    {
        auto *listener = new Listener;
        const int qemuFd = listener->createSocketPair();
        auto qemu = acceptListener(qemuFd);
        QVERIFY(listener->connectListener());
        GDBusConnection *qemuConn = qemu.get();
        QVERIFY(qemuConn);

        int lost = 0;
        connect(listener, &Listener::connectionLost, this, [&] {
            ++lost;
        });
        g_dbus_connection_close_sync(qemuConn, nullptr, nullptr);
        g_object_unref(qemuConn);
        delete listener;

        QTest::qWait(200);
        QCOMPARE(lost, 0);
    }

private Q_SLOTS:
    void outputReportsLostConnection()
    {
        reportsLostConnectionOnTheGuiThread<QemuAudioListener>();
    }

    void inputReportsLostConnection()
    {
        reportsLostConnectionOnTheGuiThread<QemuAudioInListener>();
    }

    void outputDeletedBeforeTheLossArrives()
    {
        deletedBeforeTheLossArrives<QemuAudioListener>();
    }

    void inputDeletedBeforeTheLossArrives()
    {
        deletedBeforeTheLossArrives<QemuAudioInListener>();
    }
};

QTEST_GUILESS_MAIN(AudioListenerTest)
#include "audiolistenertest.moc"
