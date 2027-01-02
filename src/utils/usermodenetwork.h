/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>

#include <memory>

#include "utils/vmconfig.h"

class NetworkThread;
class SlirpUplink;
class VirtualSwitch;

/**
 * @brief Per-VM user-mode networking, entirely inside the KEMU process.
 *
 * Replaces the external passt helper: an in-memory L2 switch hands QEMU one
 * end of a socketpair ("-netdev stream,addr.type=fd"), and a SlirpUplink port
 * terminates the traffic. The addressing follows the slirp (and QEMU
 * "-netdev user") conventions: network 10.0.2.0/24, gateway/DHCP 10.0.2.2,
 * DNS proxy 10.0.2.3, first DHCP lease 10.0.2.15.
 *
 * Switch and uplink live on their own NetworkThread, so the VM's traffic
 * does not share the GUI thread.
 *
 * No external process, no root rights, no namespaces - so user-mode
 * networking also works inside sandboxes (Flatpak), where passt's
 * unshare() is blocked.
 *
 * Port forwards bind 127.0.0.1:hostPort on the host and target the first
 * DHCP address; guests with static addresses outside the DHCP range keep
 * connectivity but are not reachable through forwards (same assumption
 * QEMU's hostfwd makes).
 */
class UserModeNetwork : public QObject
{
    Q_OBJECT

public:
    explicit UserModeNetwork(QObject *parent = nullptr);
    ~UserModeNetwork() override;

    /// Start switch and slirp uplink; apply port forwards.
    bool start(const QList<PortForwardRule> &portForwards);
    void stop();
    [[nodiscard]] bool isRunning() const;

    /// Descriptor for QEMU's "-netdev stream,addr.type=fd,addr.str=", or -1.
    /// Owned by the network: hand it to the guest process, then call
    /// releaseGuestFd().
    [[nodiscard]] int guestFd() const;

    /// Closes this side's copy once the guest process has inherited it.
    void releaseGuestFd();
    [[nodiscard]] QString lastError() const
    {
        return m_lastError;
    }

Q_SIGNALS:
    /// See SlirpUplink::portForwardsFailed().
    void portForwardsFailed(const QStringList &ports);

private:
    std::unique_ptr<NetworkThread> m_thread;
    VirtualSwitch *m_switch = nullptr;
    SlirpUplink *m_uplink = nullptr;
    int m_guestFd = -1;
    QString m_lastError;
};
