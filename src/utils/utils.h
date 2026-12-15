/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <KConfigBase>
#include <KProcess>
#include <kconfig_version.h>

#include <QApplication>
#include <QByteArray>
#include <QDir>
// #include <QMetaEnum>
#include <QProcessEnvironment>
#include <QSize>
#include <QString>
#include <QStringView>

#include "utils/uefifirmware.h"

using namespace Qt::StringLiterals;

namespace Utils
{

enum class ChecksumType {
    NONE = 0,
    SHA256,
    SHA512,
    MD5
};

// QEMU reports epoch seconds, parsed as UTC; the user wants local time in
// their own format.
inline QString formatTimestamp(const QDateTime &dt)
{
    return QLocale::system().toString(dt.toLocalTime(), QLocale::ShortFormat);
}

inline QString toString(ChecksumType type)
{
    switch (type) {
    case ChecksumType::SHA256:
        return u"SHA256"_s;
    case ChecksumType::SHA512:
        return u"SHA512"_s;
    case ChecksumType::MD5:
        return u"MD5"_s;
    case ChecksumType::NONE:
    default:
        return u"NONE"_s;
    }
}

inline ChecksumType parseChecksumType(const QString &str)
{
    if (str.compare("SHA256"_L1, Qt::CaseInsensitive) == 0)
        return ChecksumType::SHA256;
    if (str.compare("SHA512"_L1, Qt::CaseInsensitive) == 0)
        return ChecksumType::SHA512;
    if (str.compare("MD5"_L1, Qt::CaseInsensitive) == 0)
        return ChecksumType::MD5;
    if (str.compare("NONE"_L1, Qt::CaseInsensitive) == 0)
        return ChecksumType::NONE;

    return ChecksumType::NONE;
}

/**
 * @brief Generates a SHA-512 ($6$) Linux password hash for cloud-init.
 * * @param password The plaintext password.
 * @return The generated hash including the salt, or the plaintext password as a
 * fallback on failure.
 */
QString generateCloudInitPasswordHash(const QString &password);

/**
 * @brief Waits synchronously (without blocking the event loop) for a file to be
 * created.
 * @param sockPath  The absolute or relative path to the expected socket file.
 * @param timeoutMs Maximum wait time in milliseconds (default: 5000ms).
 * @return true if the file exists or was created within the timeout. false on
 * timeout.
 */
// bool waitForSocket(const QString &sockPath, int timeoutMs = 5000);

using OvmfPaths = Ovmf::Firmware;

/**
 * @brief Locates the OVMF firmware (UEFI) for a virtual machine.
 *
 * Looks in @p customDir first, then at firmware shipped with KEMU, then at the
 * firmware descriptors QEMU installs, and last for the usual file names.
 * Without Secure Boot firmware, Secure Boot falls back to plain OVMF.
 * @return Paths to the code and the variable template, both empty if nothing
 * was found.
 */
OvmfPaths findOvmfPaths(bool secureBoot = false, const QString &customDir = {});

/// Firmware directory from the settings; empty while KEMU searches automatically.
QString configuredOvmfDir();

/// Resolution every VM starts with (Settings → Display), before the guest or
/// the viewer window sets its own.
QSize defaultDisplayResolution();

struct OvmfVarsResult {
    enum class Status {
        Created,
        Present,
        FirmwareMissing,
        CopyFailed
    };
    Status status = Status::FirmwareMissing;
    QString templatePath;
    /// Secure Boot was requested, but the template has no pre-enrolled keys.
    bool keysMissing = false;
};

/**
 * @brief Makes sure a VM can boot with UEFI: the firmware is installed and the
 * VM directory holds its own copy of the matching VARS template.
 *
 * An existing VARS file is never replaced, it carries the VM's NVRAM.
 */
OvmfVarsResult ensureOvmfVars(const QDir &vmDir, bool secureBoot);

/// How a VM's variable store fits its Secure Boot setting. The store decides
/// whether Secure Boot is enforced: with keys enrolled, OVMF checks signatures
/// in every image distributions build with Secure Boot support, SMM or not;
/// without keys, Secure Boot stays in setup mode. Changing the setting does
/// not change the store a VM already has.
enum class OvmfVarsMismatch {
    None,
    KeysWithoutSecureBoot, ///< Secure Boot is off, but enforced all the same
    SecureBootWithoutKeys, ///< Secure Boot is on, but not enforced, while the template has keys
};

/// Compares the VM's OVMF_VARS.fd with its Secure Boot setting; None while there is no store.
OvmfVarsMismatch ovmfVarsMismatch(const QDir &vmDir, bool secureBoot);

/**
 * @brief Creates the VM's variable store anew from the template that fits its
 * Secure Boot setting, for a mismatch (ovmfVarsMismatch()).
 *
 * The VM's boot entries and firmware settings are lost; the previous store is
 * kept as OVMF_VARS.fd.bak, replacing an older backup. If no new store can be
 * made, the previous one stays in place.
 */
OvmfVarsResult resetOvmfVars(const QDir &vmDir, bool secureBoot);

/**
 * @brief Detects the host's configured keyboard layout via KDE System Settings.
 *
 * Uses the KConfig API to read the user's saved layout configuration directly
 * from the KDE settings file (kxkbrc).
 * Note: This returns the *primary configured* layout, not necessarily the
 * currently active one if the user actively switches layouts during a session.
 *
 * @return A QString containing the short language code of the primary layout
 * (e.g., "de").
 */
QString detectHostKeyboardLayout();

QString generateRandomMac(const QStringList &excludes = {});
bool isValidMacAddress(QStringView mac);

// Parses "52:54:00:12:34:56" into its 6 raw bytes. Returns an empty
// array for invalid input.
QByteArray macAddressToBytes(const QString &mac);

// Single-label RFC 1123 host name: [a-z0-9-], 1-63 chars, no leading or
// trailing '-'. Used for the per-network DNS names of VMs.
bool isValidDnsHostname(QStringView hostname);

// Name of a virtual network. Same character set as a VM name (see
// VMConfig::isValidVmName), but shorter: the name is a KConfig group key and
// shows up in log output, where 32 characters are plenty.
bool isValidNetworkName(QStringView name, QString *error = nullptr);

// Dot-separated list of valid host name labels, e.g. "lab.example.com".
// Capped so that "<63-char host>.<domain>" stays a legal 253-byte name.
bool isValidDnsDomain(QStringView domain);

QString quoteShellArg(const QString &arg);

// QEMU splits option strings such as "file=…,format=raw" at commas, so a
// comma inside a value has to be doubled.
QString escapeQemuOptionValue(const QString &value);

// Derives an RFC-1123 style host name from a VM name. VM names allow spaces,
// dots and underscores, host names do not.
QString vmNameToHostname(const QString &vmName);

// Installs PR_SET_PDEATHSIG=SIGTERM so the child dies with KEMU.
// Replaces any previously installed child process modifier.
// Every descriptor in inheritFds gets its CLOEXEC flag cleared, so the child
// keeps exactly those. Never combine with
// UnixProcessParameters::CloseFileDescriptors: that would close them despite
// the cleared flag.
void setDiesWithParent(KProcess *process, const QList<int> &inheritFds = {});

// The system environment, unless it offers no session bus: then libdbus and
// GDBus could attempt to spawn dbus-launch, which a seccomp sandbox with
// spawn=deny answers with SIGSYS. The bus address is set to one that fails.
QProcessEnvironment environmentWithoutDbusAutolaunch();

// Appends to a rolling tail, discarding the oldest bytes beyond maxBytes.
void appendTail(QByteArray &tail, const QByteArray &data, int maxBytes);

// Whether the file system holding `path` has requiredBytes free. If not,
// `message` says how much is required and available. A file system that
// cannot be queried counts as having room.
bool hasFreeSpace(const QString &path, qint64 requiredBytes, QString *message = nullptr);

// Bytes a file occupies on disk; less than its size if it is sparse.
qint64 allocatedSize(const QString &path);

// Colors a label's text through its palette rather than a style sheet,
// which would override the style and the user's fonts. Text as well as
// WindowText: on a Base background, labels draw with it.
void setTextColor(QWidget *widget, const QColor &color);

// Writes pending changes to disk before returning. KConfig 6.33 renamed
// sync() to syncNow() and deprecated the old name, while KEMU still builds
// against older frameworks.
inline bool syncConfig(KConfigBase &config)
{
#if KCONFIG_VERSION >= QT_VERSION_CHECK(6, 33, 0)
    return config.syncNow();
#else
    return config.sync();
#endif
}

} // namespace Utils
