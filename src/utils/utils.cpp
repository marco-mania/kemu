/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "utils.h"

#include "const.h"

#include <KConfigGroup>
#include <KFormat>
#include <KLocalizedString>
#include <KProcess>
#include <KSharedConfig>

#include <QFile>
#include <QFileInfo>
#include <QPalette>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QWidget>

#include "kemu_debug.h"

extern "C" {
char *__crypt_sha512(const char *key, const char *setting, char *output);
#include <algorithm>
#include <array>
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
}

namespace Utils
{

QString generateCloudInitPasswordHash(const QString &password)
{
    if (password.isEmpty()) {
        return password;
    }

    // Generate a random salt (16 characters)
    // Allowed characters for crypt() salts are [a-zA-Z0-9./]
    const QString chars = u"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./"_s;

    // $6$ defines the SHA-512 algorithm
    QString salt = u"$6$"_s;
    for (int i = 0; i < 16; ++i) {
        salt.append(chars.at(QRandomGenerator::global()->bounded(chars.length())));
    }
    salt.append(u"$"_s); // Salt terminator

    // Convert Qt strings to proper C strings (UTF-8)
    const QByteArray passBytes = password.toUtf8();
    const QByteArray saltBytes = salt.toUtf8();

    char outputBuffer[128] = {0};

    const char *hashResult = __crypt_sha512(passBytes.constData(), saltBytes.constData(), outputBuffer);

    if (hashResult && qstrcmp(hashResult, "*") != 0) {
        return QString::fromUtf8(hashResult);
    }

    qCWarning(KEMU) << "Failed to generate cloud-init hash via __crypt_sha512!";

    return u"!"_s;
}

namespace
{

OvmfPaths findFirmware(bool secureBoot, const QString &customDir)
{
    if (!customDir.isEmpty()) {
        const OvmfPaths custom = Ovmf::fromFileNames({customDir}, secureBoot);
        if (custom.isValid())
            return custom;
    }

    // Firmware shipped next to our own binaries always wins.
    const QDir prefix(QCoreApplication::applicationDirPath() + u"/.."_s);
    OvmfPaths firmware = Ovmf::fromDescriptors({prefix.absoluteFilePath(u"share/qemu/firmware"_s)}, secureBoot);
    if (firmware.isValid())
        return firmware;
    firmware = Ovmf::fromFileNames({prefix.absoluteFilePath(u"share/qemu"_s), prefix.absoluteFilePath(u"share/kemu/ovmf"_s)}, secureBoot);
    if (firmware.isValid())
        return firmware;

    // Where QEMU and libvirt look, the user's own descriptors first.
    const QString userDescriptors = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/qemu/firmware"_s;
    const QStringList descriptorDirs = {u"/etc/qemu/firmware"_s, u"/usr/share/qemu/firmware"_s};
    static const QStringList systemDirs = {u"/usr/share/edk2/x64"_s,
                                           u"/usr/share/edk2/ovmf"_s,
                                           u"/usr/share/OVMF"_s,
                                           u"/usr/share/ovmf"_s,
                                           u"/usr/share/qemu"_s};

    firmware = Ovmf::fromDescriptors(QStringList{userDescriptors} + descriptorDirs, secureBoot);
    if (firmware.isValid())
        return firmware;
    firmware = Ovmf::fromFileNames(systemDirs, secureBoot);
    if (firmware.isValid())
        return firmware;

    // Only present when a host OS is mounted into the namespace.
    const QString host = u"/run/host"_s;
    if (!QFileInfo::exists(host + u"/usr"_s))
        return {};
    firmware = Ovmf::fromDescriptors(descriptorDirs, secureBoot, host);
    if (firmware.isValid())
        return firmware;
    QStringList hostDirs;
    for (const QString &dir : systemDirs)
        hostDirs << host + dir;
    return Ovmf::fromFileNames(hostDirs, secureBoot);
}

} // namespace

OvmfPaths findOvmfPaths(bool secureBoot, const QString &customDir)
{
    if (secureBoot) {
        const OvmfPaths sb = findFirmware(true, customDir);
        if (sb.isValid())
            return sb;
        // Fall through to plain OVMF, as before.
    }
    return findFirmware(false, customDir);
}

QSize defaultDisplayResolution()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    const QSize size(general.readEntry("DisplayWidth", KEMUConst::DefaultDisplaySize.width()),
                     general.readEntry("DisplayHeight", KEMUConst::DefaultDisplaySize.height()));
    return size.isValid() && !size.isEmpty() ? size : KEMUConst::DefaultDisplaySize;
}

QString configuredOvmfDir()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    const QString dir = general.readEntry("OvmfPath", QString());
    // Older settings have no box: an empty path meant searching automatically.
    return general.readEntry("OvmfSearchAutomatically", dir.isEmpty()) ? QString() : dir;
}

OvmfVarsResult ensureOvmfVars(const QDir &vmDir, bool secureBoot)
{
    OvmfVarsResult result;
    const OvmfPaths ovmf = findOvmfPaths(secureBoot, configuredOvmfDir());
    if (ovmf.codePath.isEmpty())
        return result;

    const QString target = vmDir.filePath(KEMUConst::OvmfVarsFileName);
    if (QFileInfo::exists(target)) {
        result.status = OvmfVarsResult::Status::Present;
        return result;
    }
    if (ovmf.varsPath.isEmpty())
        return result;

    result.templatePath = ovmf.varsPath;
    result.keysMissing = secureBoot && !ovmf.keysEnrolled;

    // Templates are read-only; QEMU writes the NVRAM into this copy.
    if (!QFile::copy(ovmf.varsPath, target) || !QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner)) {
        QFile::remove(target);
        result.status = OvmfVarsResult::Status::CopyFailed;
        return result;
    }

    result.status = OvmfVarsResult::Status::Created;
    return result;
}

OvmfVarsMismatch ovmfVarsMismatch(const QDir &vmDir, bool secureBoot)
{
    const QString vars = vmDir.filePath(KEMUConst::OvmfVarsFileName);
    if (!QFileInfo::exists(vars))
        return OvmfVarsMismatch::None;

    const bool keys = Ovmf::hasEnrolledKeys(vars);
    if (!secureBoot && keys)
        return OvmfVarsMismatch::KeysWithoutSecureBoot;
    if (secureBoot && !keys) {
        // Only worth a word if a template with keys can be had.
        const OvmfPaths ovmf = findOvmfPaths(true, configuredOvmfDir());
        if (ovmf.secureBoot && ovmf.keysEnrolled)
            return OvmfVarsMismatch::SecureBootWithoutKeys;
    }
    return OvmfVarsMismatch::None;
}

OvmfVarsResult resetOvmfVars(const QDir &vmDir, bool secureBoot)
{
    const OvmfPaths ovmf = findOvmfPaths(secureBoot, configuredOvmfDir());
    if (!ovmf.isValid())
        return {};

    const QString target = vmDir.filePath(KEMUConst::OvmfVarsFileName);
    const QString backup = vmDir.filePath(KEMUConst::OvmfVarsBackupFileName);
    QFile::remove(backup);
    if (QFileInfo::exists(target) && !QFile::rename(target, backup)) {
        OvmfVarsResult result;
        result.status = OvmfVarsResult::Status::CopyFailed;
        result.templatePath = ovmf.varsPath;
        return result;
    }

    const OvmfVarsResult result = ensureOvmfVars(vmDir, secureBoot);
    if (result.status != OvmfVarsResult::Status::Created) {
        QFile::remove(target);
        QFile::rename(backup, target);
    }
    return result;
}

QString detectHostKeyboardLayout()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kxkbrc"_s);
    const KConfigGroup layoutGroup(config, u"Layout"_s);

    const QStringList layouts = layoutGroup.readEntry(u"LayoutList"_s, QStringList());

    if (!layouts.isEmpty())
        return layouts.first().left(2);

    // Fallback
    return QLocale::system().name().left(2);
}

QString generateRandomMac(const QStringList &excludes)
{
    QRandomGenerator *rng = QRandomGenerator::global();
    QString mac;
    do {
        mac = u"52:54:00:%1:%2:%3"_s.arg(rng->bounded(256), 2, 16, QChar(u'0'))
                  .arg(rng->bounded(256), 2, 16, QChar(u'0'))
                  .arg(rng->bounded(256), 2, 16, QChar(u'0'));
    } while (excludes.contains(mac, Qt::CaseInsensitive));
    return mac;
}

static bool isHex(QChar c)
{
    const ushort u = c.unicode();
    return (u >= u'0' && u <= u'9') || (u >= u'A' && u <= u'F') || (u >= u'a' && u <= u'f');
}

bool isValidMacAddress(QStringView mac)
{
    if (mac.size() != 17)
        return false;

    for (int i = 0; i < 17; ++i) {
        const QChar c = mac.at(i);
        if (i % 3 == 2) { // Positionen 2, 5, 8, 11, 14
            if (c != u':')
                return false;
        } else {
            if (!isHex(c))
                return false;
        }
    }
    return true;
}

QByteArray macAddressToBytes(const QString &mac)
{
    if (!isValidMacAddress(mac))
        return {};

    QByteArray result;
    result.reserve(6);
    const QStringList parts = mac.split(u':');
    for (const QString &part : parts)
        result.append(char(part.toUInt(nullptr, 16)));
    return result;
}

static bool isAlphaNum(QChar c)
{
    const ushort u = c.toLower().unicode();
    return (u >= u'a' && u <= u'z') || (u >= u'0' && u <= u'9');
}

bool isValidDnsHostname(QStringView label)
{
    const qsizetype len = label.size();

    if (len < 1 || len > 63)
        return false;

    for (qsizetype i = 0; i < len; ++i) {
        const QChar c = label.at(i);
        if (i == 0 || i == len - 1) {
            // First and last character must not be a hyphen
            if (!isAlphaNum(c))
                return false;
        } else {
            if (!isAlphaNum(c) && c != u'-')
                return false;
        }
    }
    return true;
}

bool isValidNetworkName(QStringView name, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    if (name.isEmpty())
        return fail(i18n("A name is required."));
    if (name.size() > 32)
        return fail(i18n("The name must not be longer than 32 characters."));

    for (const QChar c : name) {
        const ushort u = c.unicode();
        const bool ok = (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9') || u == u'_' || u == u'-' || u == u'.' || u == u' ';
        if (!ok)
            return fail(i18n("Only letters, digits, spaces and the characters _ - . are allowed."));
    }

    // The name becomes a directory: "." and ".." would escape the runtime
    // directory, a leading dot would hide it.
    if (name.startsWith(u'.') || name.endsWith(u'.'))
        return fail(i18n("The name must not start or end with a dot."));

    return true;
}

bool isValidDnsDomain(QStringView domain)
{
    if (domain.isEmpty() || domain.size() > 189)
        return false;

    const QList<QStringView> labels = domain.split(u'.');
    return std::all_of(labels.cbegin(), labels.cend(), [](QStringView label) {
        return isValidDnsHostname(label);
    });
}

QString quoteShellArg(const QString &arg)
{
    QString escaped = arg;
    escaped.replace(u'\'', u"'\\''"_s);
    return u"'"_s + escaped + u"'"_s;
}

QString escapeQemuOptionValue(const QString &value)
{
    QString escaped = value;
    escaped.replace(u',', u",,"_s);
    return escaped;
}

QString vmNameToHostname(const QString &vmName)
{
    QString host;
    host.reserve(vmName.size());

    for (const QChar c : vmName.toLower()) {
        if (c.isLetterOrNumber() && c.unicode() < 128)
            host.append(c);
        else if (!host.isEmpty() && !host.endsWith(u'-'))
            host.append(u'-');
    }

    while (host.endsWith(u'-'))
        host.chop(1);

    return host.isEmpty() ? u"kemu-vm"_s : host.left(63);
}

void setDiesWithParent(KProcess *process, const QList<int> &inheritFds)
{
    // Copied into a plain array: the modifier runs in the child between fork
    // and exec, where touching a shared container is not safe.
    constexpr qsizetype kMaxInheritedFds = 4;
    std::array<int, kMaxInheritedFds> fds{};
    fds.fill(-1);
    const qsizetype count = std::min(inheritFds.size(), kMaxInheritedFds);
    for (qsizetype i = 0; i < count; ++i)
        fds[i] = inheritFds.at(i);
    if (inheritFds.size() > kMaxInheritedFds)
        qCWarning(KEMU) << "setDiesWithParent: ignoring" << (inheritFds.size() - kMaxInheritedFds) << "descriptors beyond the limit";

    // Runs in the child between fork and exec, so it must stay
    // async-signal-safe.
    process->setChildProcessModifier([fds, count] {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        for (qsizetype i = 0; i < count; ++i) {
            if (fds[i] >= 0)
                fcntl(fds[i], F_SETFD, 0);
        }
    });
}

QProcessEnvironment environmentWithoutDbusAutolaunch()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Both libraries try $XDG_RUNTIME_DIR/bus (the systemd user bus) first.
    const QString runtimeDir = env.value(u"XDG_RUNTIME_DIR"_s);
    if (!env.contains(u"DBUS_SESSION_BUS_ADDRESS"_s) && (runtimeDir.isEmpty() || !QFileInfo::exists(runtimeDir + u"/bus"_s)))
        env.insert(u"DBUS_SESSION_BUS_ADDRESS"_s, u"disabled:"_s);
    return env;
}

void appendTail(QByteArray &tail, const QByteArray &data, int maxBytes)
{
    tail.append(data);
    if (tail.size() > maxBytes)
        tail.remove(0, tail.size() - maxBytes);
}

bool hasFreeSpace(const QString &path, qint64 requiredBytes, QString *message)
{
    const QStorageInfo storage(path);
    if (!storage.isValid() || !storage.isReady())
        return true;
    if (storage.bytesAvailable() >= requiredBytes)
        return true;

    if (message) {
        const KFormat format;
        *message = i18n("Not enough free disk space.\nRequired: %1\nAvailable: %2",
                        format.formatByteSize(requiredBytes),
                        format.formatByteSize(storage.bytesAvailable()));
    }
    return false;
}

qint64 allocatedSize(const QString &path)
{
    struct stat st{};
    if (::stat(QFile::encodeName(path).constData(), &st) != 0)
        return QFileInfo(path).size();
    return qint64(st.st_blocks) * 512;
}

void setTextColor(QWidget *widget, const QColor &color)
{
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, color);
    palette.setColor(QPalette::Text, color);
    widget->setPalette(palette);
}

} // namespace Utils
