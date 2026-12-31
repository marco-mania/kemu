/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QSize>
#include <QTimer>

#include <chrono>

// Keeps a viewer window and its guest display the same size, whichever of
// them changes. A window size the user chose is asked of the guest; where the
// guest does not take it, the image is to be scaled. Without a chosen size,
// and when a running guest changes its resolution by itself, the window
// follows.
class SizeMatcher : public QObject
{
    Q_OBJECT

public:
    struct Times {
        std::chrono::milliseconds settle = std::chrono::milliseconds(400); // the window holds still
        std::chrono::milliseconds answer = std::chrono::seconds(4); // the guest takes a size
        std::chrono::milliseconds choice = std::chrono::milliseconds(600); // no passing mode switch
        std::chrono::milliseconds boot = std::chrono::seconds(60); // firmware and drivers switch modes
        std::chrono::milliseconds booted = std::chrono::seconds(10); // ... no more, having the size of the window
    };

    // Why the room for the guest display changed.
    enum class Reason {
        User, // also the compositor, by tiling the window for example
        Fitted, // the window took the size of the guest
        Other,
    };

    explicit SizeMatcher(QObject *parent = nullptr);
    SizeMatcher(const Times &times, QObject *parent); // for the test

    void setEnabled(bool enabled);
    [[nodiscard]] bool isEnabled() const
    {
        return m_enabled;
    }

    void setGuestCanFollow(bool canFollow);
    [[nodiscard]] bool guestCanFollow() const
    {
        return m_canFollow;
    }
    // From now on the guest cannot follow. It gets @p size, unless its user
    // chose another.
    void pinGuest(const QSize &size);
    // The guest boots: its modes are no choice of its user.
    void guestRestarted();

    // Whether the window has a size of its own to keep.
    void setWindowChosen(bool chosen);
    [[nodiscard]] bool isWindowChosen() const
    {
        return m_chosen;
    }

    // Room for the guest display, in physical pixels.
    void setWindowSize(const QSizeF &size, Reason reason);
    // What the guest shows; empty without a display.
    void setGuestSize(const QSize &size);

    // @p size as a guest resolution: whole pixels, within what virtio-gpu takes.
    [[nodiscard]] static QSize guestSizeFor(const QSizeF &size);
    // Whether @p guest fits @p window but for a few pixels: some guests round
    // a mode, and a window has no fractions of a logical pixel.
    [[nodiscard]] static bool isClose(const QSizeF &window, const QSize &guest);

Q_SIGNALS:
    void sizeRequested(const QSize &size);
    void windowShouldFollow();
    // A window size the user chose, or the guest for them, stands.
    void windowSettled();
    // The guest still shows @p guest some time after it was asked.
    void notFollowed(const QSize &wanted, const QSize &guest);

private:
    void onSettled();
    void onAnswerDue();
    void onChoice();
    void stopTimers();

    const Times m_times;
    bool m_enabled = false;
    bool m_canFollow = false;
    bool m_chosen = false;
    bool m_guestChose = false; // its size, after it was asked last
    QSize m_wanted;
    QSize m_asked;
    QSize m_guest; // the last it showed
    QTimer m_settleTimer;
    QTimer m_answerTimer;
    QTimer m_choiceTimer;
    QTimer m_bootTimer;
};
