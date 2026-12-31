// SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dbusdisplay/sizematcher.h"

namespace
{
constexpr QSize MinSize(320, 200);
constexpr QSize MaxSize(8192, 8192); // the limit of Linux' virtio-gpu driver
constexpr int Rounding = 8; // some guests round a mode to multiples of 8 pixels
}

SizeMatcher::SizeMatcher(QObject *parent)
    : SizeMatcher(Times(), parent)
{
}

SizeMatcher::SizeMatcher(const Times &times, QObject *parent)
    : QObject(parent)
    , m_times(times)
{
    const auto setUp = [this](QTimer &timer, std::chrono::milliseconds interval, auto slot) {
        timer.setSingleShot(true);
        timer.setInterval(interval);
        connect(&timer, &QTimer::timeout, this, slot);
    };
    setUp(m_settleTimer, times.settle, &SizeMatcher::onSettled);
    setUp(m_answerTimer, times.answer, &SizeMatcher::onAnswerDue);
    setUp(m_choiceTimer, times.choice, &SizeMatcher::onChoice);
    m_bootTimer.setSingleShot(true);
}

QSize SizeMatcher::guestSizeFor(const QSizeF &size)
{
    // Rounded, not cut: with fractional scaling, a fullscreen window may be
    // half a pixel short of its screen.
    return size.toSize().expandedTo(MinSize).boundedTo(MaxSize);
}

bool SizeMatcher::isClose(const QSizeF &window, const QSize &guest)
{
    const QSizeF spare = window - guest;
    return spare.width() > -1 && spare.height() > -1 && spare.width() < Rounding && spare.height() < Rounding;
}

void SizeMatcher::stopTimers()
{
    m_settleTimer.stop();
    m_answerTimer.stop();
    m_choiceTimer.stop();
}

void SizeMatcher::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    m_asked = {};
    stopTimers();
    if (enabled && m_chosen)
        m_settleTimer.start();
}

void SizeMatcher::setGuestCanFollow(bool canFollow)
{
    if (m_canFollow == canFollow)
        return;
    m_canFollow = canFollow;
    m_asked = {};
    stopTimers();
    if (m_enabled && m_chosen)
        m_settleTimer.start();
}

void SizeMatcher::pinGuest(const QSize &size)
{
    setGuestCanFollow(false);
    if (m_enabled && !m_guestChose)
        Q_EMIT sizeRequested(size);
}

void SizeMatcher::guestRestarted()
{
    m_choiceTimer.stop();
    m_bootTimer.start(m_times.boot);
}

void SizeMatcher::setWindowChosen(bool chosen)
{
    m_chosen = chosen;
    if (!chosen)
        stopTimers();
}

void SizeMatcher::setWindowSize(const QSizeF &size, Reason reason)
{
    if (m_enabled && reason == Reason::User)
        m_chosen = true;

    const QSize wanted = guestSizeFor(size);
    const bool changed = m_wanted != wanted;
    m_wanted = wanted;
    if (!m_enabled || !m_chosen)
        return;

    if (reason == Reason::Fitted) {
        stopTimers();
        m_asked = m_wanted;
        Q_EMIT windowSettled();
    } else if (changed) {
        stopTimers();
        m_settleTimer.start();
    }
}

void SizeMatcher::setGuestSize(const QSize &size)
{
    // It also shows nothing for a moment, on a mode switch or a locked screen.
    if (size.isEmpty() || m_guest == size)
        return;
    const bool first = m_guest.isEmpty();
    m_guest = size;
    if (!m_enabled)
        return;

    m_choiceTimer.stop();
    if (!m_chosen)
        Q_EMIT windowShouldFollow();
    if (!m_canFollow)
        return;

    const bool booting = m_bootTimer.isActive();
    if (m_chosen) {
        if (m_guest == m_wanted || (m_answerTimer.isActive() && isClose(m_wanted, m_guest))) {
            m_answerTimer.stop();
            if (booting)
                m_bootTimer.start(m_times.booted);
            return;
        }
        if (booting && m_bootTimer.intervalAsDuration() == m_times.booted)
            m_bootTimer.start(m_times.boot);
        if (m_settleTimer.isActive() || m_answerTimer.isActive())
            return;
        // The firmware had the size of the window by chance.
        if (booting && m_asked != m_wanted)
            m_settleTimer.start();
    }
    if (!booting && !first)
        m_choiceTimer.start();
}

void SizeMatcher::onSettled()
{
    Q_EMIT windowSettled();
    if (!m_canFollow || m_wanted.isEmpty() || m_guest == m_wanted || m_asked == m_wanted)
        return;
    m_asked = m_wanted;
    m_guestChose = false;
    m_answerTimer.start();
    Q_EMIT sizeRequested(m_wanted);
}

void SizeMatcher::onAnswerDue()
{
    if (!m_guest.isEmpty() && !isClose(m_wanted, m_guest))
        Q_EMIT notFollowed(m_wanted, m_guest);
}

void SizeMatcher::onChoice()
{
    m_guestChose = true;
    if (m_chosen)
        Q_EMIT windowShouldFollow();
    // QEMU ignores the size it was told last, so tell it this one, too, or
    // the guest could not be asked for the one before.
    Q_EMIT sizeRequested(m_guest);
}
