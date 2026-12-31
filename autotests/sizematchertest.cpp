// SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QSignalSpy>
#include <QTest>

#include "dbusdisplay/sizematcher.h"

using namespace std::chrono_literals;
using Reason = SizeMatcher::Reason;

namespace
{
constexpr SizeMatcher::Times Times{.settle = 40ms, .answer = 80ms, .choice = 60ms, .boot = 1500ms, .booted = 300ms};
// Long enough for the first three, too short for the others.
constexpr int WaitMs = 200;

struct Fixture {
    SizeMatcher matcher{Times, nullptr};
    QSignalSpy requests{&matcher, &SizeMatcher::sizeRequested};
    QSignalSpy follows{&matcher, &SizeMatcher::windowShouldFollow};
    QSignalSpy settled{&matcher, &SizeMatcher::windowSettled};
    QSignalSpy notes{&matcher, &SizeMatcher::notFollowed};

    // A guest that runs and shows 1280 × 800 in a window of that size.
    explicit Fixture(bool canFollow = true)
    {
        matcher.setGuestCanFollow(canFollow);
        matcher.setEnabled(true);
        matcher.setGuestSize({1280, 800});
        matcher.setWindowSize(QSizeF(1280, 800), Reason::Fitted);
        clear();
    }

    void drag(int width, int height)
    {
        matcher.setWindowSize(QSizeF(width, height), Reason::User);
    }

    // The user drags the window, and the guest follows.
    void dragFollowed(int width, int height)
    {
        drag(width, height);
        QVERIFY(requests.wait(WaitMs));
        matcher.setGuestSize({width, height});
        QTest::qWait(WaitMs);
        clear();
    }

    void clear()
    {
        requests.clear();
        follows.clear();
        settled.clear();
        notes.clear();
    }

    QList<QSize> requested() const
    {
        QList<QSize> sizes;
        for (const QList<QVariant> &request : requests)
            sizes << request.first().toSize();
        return sizes;
    }
};
}

class SizeMatcherTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void sizeFor_data()
    {
        QTest::addColumn<QSizeF>("window");
        QTest::addColumn<QSize>("guest");
        QTest::newRow("whole pixels") << QSizeF(1600, 900) << QSize(1600, 900);
        // 3440 pixels at 150 %: 2293 logical ones.
        QTest::newRow("fractional scaling, short") << QSizeF(2293 * 1.5, 960 * 1.5) << QSize(3440, 1440);
        QTest::newRow("fractional scaling, over") << QSizeF(1001 * 1.25, 800) << QSize(1251, 800);
        QTest::newRow("tiny") << QSizeF(100, 50) << QSize(320, 200);
        QTest::newRow("huge") << QSizeF(20000, 9000) << QSize(8192, 8192);
    }

    void sizeFor()
    {
        QFETCH(QSizeF, window);
        QFETCH(QSize, guest);
        QCOMPARE(SizeMatcher::guestSizeFor(window), guest);
    }

    void isClose_data()
    {
        QTest::addColumn<QSizeF>("window");
        QTest::addColumn<bool>("close");
        QTest::newRow("same") << QSizeF(1600, 900) << true;
        QTest::newRow("guest rounds down") << QSizeF(1607, 907) << true;
        QTest::newRow("a fraction short") << QSizeF(1599.5, 900) << true;
        QTest::newRow("larger") << QSizeF(1608, 900) << false;
        QTest::newRow("a pixel short") << QSizeF(1600, 899) << false;
    }

    void isClose()
    {
        QFETCH(QSizeF, window);
        QFETCH(bool, close);
        QCOMPARE(SizeMatcher::isClose(window, QSize(1600, 900)), close);
    }

    void draggingAsksOnce()
    {
        Fixture f;
        for (int width = 1300; width <= 1600; width += 50)
            f.drag(width, 900);
        QCOMPARE(f.requests.count(), 0);
        QVERIFY(f.requests.wait(WaitMs));
        QCOMPARE(f.requested(), QList<QSize>{QSize(1600, 900)});

        f.matcher.setGuestSize({1600, 900});
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count(), 1);
        QCOMPARE(f.settled.count(), 1);
        QCOMPARE(f.follows.count(), 0);
        QCOMPARE(f.notes.count(), 0);
    }

    void nothingWhileOff()
    {
        Fixture f;
        f.matcher.setEnabled(false);
        f.drag(1600, 900);
        f.matcher.setGuestSize({1024, 768});
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count() + f.follows.count() + f.settled.count(), 0);
        QVERIFY(!f.matcher.isWindowChosen());

        // Turned on, it goes by the window as it is.
        f.matcher.setWindowChosen(true);
        f.matcher.setEnabled(true);
        QVERIFY(f.requests.wait(WaitMs));
        QCOMPARE(f.requested(), QList<QSize>{QSize(1600, 900)});

        f.matcher.setEnabled(false);
        QTest::qWait(WaitMs);
        QCOMPARE(f.notes.count(), 0);
    }

    // The guest's user changes the resolution.
    void windowFollowsTheGuest()
    {
        Fixture f;
        f.dragFollowed(1600, 900);
        f.matcher.setGuestSize({1024, 768});
        QCOMPARE(f.follows.count(), 0); // may be a passing switch
        QVERIFY(f.follows.wait(WaitMs));
        // QEMU learns of it, ...
        QCOMPARE(f.requested(), QList<QSize>{QSize(1024, 768)});
        f.matcher.setWindowSize(QSizeF(1024, 768), Reason::Fitted);
        QCOMPARE(f.settled.count(), 1);

        // ... as it would ignore this request otherwise.
        f.drag(1600, 900);
        QTest::qWait(WaitMs);
        QCOMPARE(f.requested(), (QList<QSize>{QSize(1024, 768), QSize(1600, 900)}));
    }

    void passingSwitch()
    {
        Fixture f;
        f.dragFollowed(1600, 900);
        f.matcher.setGuestSize({1024, 768});
        f.matcher.setGuestSize({1600, 900});
        // A locked screen shows nothing for a while.
        f.matcher.setGuestSize({});
        f.matcher.setGuestSize({1600, 900});
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count() + f.follows.count(), 0);
    }

    // Without a size of its own, the window follows at once, and through all
    // modes of the firmware.
    void windowNotChosen()
    {
        Fixture f;
        f.matcher.guestRestarted();
        f.matcher.setGuestSize({720, 400});
        f.matcher.setGuestSize({1920, 1080});
        QCOMPARE(f.follows.count(), 2);
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count(), 0); // or the guest would boot with 720 × 400
    }

    void chosenWindowStaysWhileBooting()
    {
        Fixture f;
        f.dragFollowed(1600, 900);
        f.matcher.guestRestarted();
        for (const QSize &mode : {QSize(720, 400), QSize(1024, 768)}) {
            f.matcher.setGuestSize(mode);
            QTest::qWait(WaitMs);
        }
        f.matcher.setGuestSize({1600, 900}); // its driver
        f.matcher.setGuestSize({1280, 1024});
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count() + f.follows.count(), 0);

        // It has booted once it kept the size of the window for a while.
        f.matcher.setGuestSize({1600, 900});
        QTest::qWait(400);
        f.matcher.setGuestSize({1280, 1024});
        QVERIFY(f.follows.wait(WaitMs));
    }

    // The next start of a VM with a window size of its own.
    void chosenWindowAtStart()
    {
        SizeMatcher matcher(Times, nullptr);
        QSignalSpy requests(&matcher, &SizeMatcher::sizeRequested);
        matcher.guestRestarted();
        matcher.setGuestCanFollow(true);
        matcher.setWindowChosen(true);
        matcher.setWindowSize(QSizeF(1280, 800), Reason::Other);
        matcher.setEnabled(true);
        // The firmware has that size by chance, the driver another.
        matcher.setGuestSize({1280, 800});
        QTest::qWait(WaitMs);
        QCOMPARE(requests.count(), 0);
        matcher.setGuestSize({1920, 1080});
        QVERIFY(requests.wait(WaitMs));
        QCOMPARE(requests.first().first().toSize(), QSize(1280, 800));
    }

    void guestThatCannotFollow()
    {
        Fixture f(false);
        f.matcher.setGuestSize({640, 480});
        QCOMPARE(f.follows.count(), 1);

        f.drag(1600, 900);
        QTest::qWait(WaitMs);
        QCOMPARE(f.settled.count(), 1);
        f.matcher.setGuestSize({720, 400});
        QTest::qWait(WaitMs);
        QCOMPARE(f.follows.count(), 1);
        QCOMPARE(f.requests.count() + f.notes.count(), 0);
    }

    // While further displays are open.
    void pinnedGuest()
    {
        Fixture f;
        f.dragFollowed(1600, 900);
        f.matcher.pinGuest({1280, 800});
        QCOMPARE(f.requested(), QList<QSize>{QSize(1280, 800)});
        f.matcher.setGuestSize({1280, 800});
        f.drag(1700, 900);
        QTest::qWait(WaitMs);
        QCOMPARE(f.settled.count(), 1);
        QCOMPARE(f.requests.count(), 1);
        QCOMPARE(f.follows.count(), 0);

        f.matcher.setGuestCanFollow(true);
        QVERIFY(f.requests.wait(WaitMs));
        QCOMPARE(f.requested(), (QList<QSize>{QSize(1280, 800), QSize(1700, 900)}));
    }

    void pinnedBeforeItFollowed()
    {
        Fixture f;
        f.drag(1600, 900);
        QVERIFY(f.requests.wait(WaitMs));
        f.matcher.pinGuest({1280, 800});
        QTest::qWait(WaitMs);
        QCOMPARE(f.requested(), (QList<QSize>{QSize(1600, 900), QSize(1280, 800)}));
        QCOMPARE(f.notes.count(), 0);
    }

    void pinnedGuestKeepsItsChoice()
    {
        Fixture f;
        f.matcher.setGuestSize({1024, 768});
        QTest::qWait(WaitMs);
        f.clear();
        f.matcher.pinGuest({1280, 800});
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count(), 0);

        // Asked for another size since, it has none.
        f.matcher.setGuestCanFollow(true);
        f.dragFollowed(1600, 900);
        f.matcher.pinGuest({1280, 800});
        QCOMPARE(f.requested(), QList<QSize>{QSize(1280, 800)});
    }

    void notPinnedWhileOff()
    {
        Fixture f;
        f.matcher.setEnabled(false);
        f.matcher.pinGuest({1280, 800});
        QCOMPARE(f.requests.count(), 0);
    }

    // Every request hotplugs the guest's monitor.
    void refusedSizeIsNotAskedAgain()
    {
        Fixture f;
        f.drag(1600, 900);
        QVERIFY(f.requests.wait(WaitMs));
        f.drag(1700, 900);
        f.drag(1600, 900);
        QTest::qWait(WaitMs);
        QCOMPARE(f.requests.count(), 1);
    }

    void notes_data()
    {
        QTest::addColumn<QSize>("guest");
        QTest::addColumn<int>("notes");
        QTest::newRow("stays") << QSize(1280, 800) << 1;
        QTest::newRow("another height") << QSize(1601, 1000) << 1;
        QTest::newRow("follows") << QSize(1601, 901) << 0;
        QTest::newRow("rounded to 8 pixels") << QSize(1600, 896) << 0;
    }

    void notes()
    {
        QFETCH(QSize, guest);
        QFETCH(int, notes);
        Fixture f;
        f.drag(1601, 901);
        QVERIFY(f.requests.wait(WaitMs));
        f.matcher.setGuestSize(guest);
        QTest::qWait(WaitMs);
        QCOMPARE(f.notes.count(), notes);
        QCOMPARE(f.follows.count(), 0);
        QCOMPARE(f.requests.count(), 1);
        if (notes > 0) {
            QCOMPARE(f.notes.first().at(0).toSize(), QSize(1601, 901));
            QCOMPARE(f.notes.first().at(1).toSize(), guest);
        }
    }
};

QTEST_GUILESS_MAIN(SizeMatcherTest)

#include "sizematchertest.moc"
