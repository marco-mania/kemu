/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>

#include <qpa/qwindowsysteminterface.h>

#include "utils/windowopened.h"

namespace
{

class Window : public QWidget
{
public:
    bool event(QEvent *event) override
    {
        const bool handled = QWidget::event(event);
        if (event->type() == QEvent::Show && event->spontaneous())
            ++spontaneousShows;
        opened = opened || isWindowOpened(this, event);
        return handled;
    }

    int spontaneousShows = 0;
    bool opened = false;
};

} // namespace

class WindowOpenedTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void startsMinimized()
    {
        Window window;
        window.showMinimized();
        // What Qt makes of the first configure event under Wayland.
        QWindowSystemInterface::handleWindowStateChanged<QWindowSystemInterface::SynchronousDelivery>(window.windowHandle(), Qt::WindowNoState);
        QVERIFY(!window.isMinimized());
        QCOMPARE(window.spontaneousShows, 1);
        QVERIFY(!window.opened);

        // The task bar, or a second "kemu".
        window.activateWindow();
        QTRY_VERIFY(window.opened);
    }

    void startsHidden()
    {
        Window window;
        window.setAttribute(Qt::WA_ShowWithoutActivating);
        window.winId();
        QVERIFY(!window.opened);
        window.show();
        QVERIFY(window.opened);
    }
};

QTEST_MAIN(WindowOpenedTest)

#include "windowopenedtest.moc"
