/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDialog>
#include <QPointer>
#include <QTest>
#include <QTimer>

#include "utils/modaldialog.h"

namespace
{

// Closes itself and opens dialogs on the stack, as the main window does.
class Window : public QWidget
{
    Q_OBJECT

public:
    Window()
    {
        setAttribute(Qt::WA_DeleteOnClose);
        show();
    }

    void quit()
    {
        if (postponedByDialog(this, &Window::quit))
            return;
        ++closed;
        close();
    }

    // Runs @p inside while the dialog is open.
    template<typename F>
    void ask(F inside)
    {
        QDialog dialog(this);
        QTimer::singleShot(0, &dialog, [&dialog, inside] {
            inside();
            dialog.reject();
        });
        dialog.exec();
        ++returned;
    }

    int closed = 0;
    int returned = 0;
};

} // namespace

class ModalDialogTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void noDialog()
    {
        const QPointer<Window> window = new Window;
        window->quit();
        QTRY_VERIFY(!window);
    }

    void waitsForTheDialog()
    {
        const QPointer<Window> window = new Window;
        window->ask([window] {
            window->quit();
            window->quit(); // asked twice, closed once
            QTest::qWait(50);
            QVERIFY(window);
            QCOMPARE(window->closed, 0);
        });
        QVERIFY(window);
        QCOMPARE(window->returned, 1);
        QCOMPARE(window->closed, 0);
        QCoreApplication::sendPostedEvents(window, QEvent::MetaCall);
        QCOMPARE(window->closed, 1);
        QTRY_VERIFY(!window);
    }

    void waitsForNestedDialogs()
    {
        const QPointer<Window> window = new Window;
        window->ask([window] {
            window->ask([window] {
                window->quit();
            });
            QTest::qWait(50); // the inner one is gone, the outer still open
            QVERIFY(window);
            QCOMPARE(window->closed, 0);
        });
        QVERIFY(window);
        QCOMPARE(window->returned, 2);
        QTRY_VERIFY(!window);
    }
};

QTEST_MAIN(ModalDialogTest)

#include "modaldialogtest.moc"
