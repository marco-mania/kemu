/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "vmoverviewcontent.h"

#include <QFileInfo>
#include <QPainter>
#include <QSvgRenderer>
#include <QTextDocument>

#include <KLocalizedString>

#include <algorithm>

#include "const.h"
#include "models/virtualenvironmentmodel.h"
#include "utils/diskimagecheck.h"
#include "utils/guestagentclient.h"
#include "utils/imagedatabase.h"
#include "utils/keyspecs.h"
#include "utils/qemucommandbuilder.h"
#include "utils/virtualnetworkmanager.h"
#include "utils/vmconfig.h"

using namespace Qt::StringLiterals;
using VmOverviewContent::Context;

namespace
{
using Card = VmOverview::Card;

bool isLive(const VmEntry *entry)
{
    return entry && (entry->state == VmEntry::State::Running || entry->state == VmEntry::State::Deploying);
}

void describeState(VmOverview::Content &content, const VmEntry *entry)
{
    using State = VmEntry::State;
    using Tone = VmOverview::Tone;
    const auto busy = [&content](const QString &status) {
        content.status = status;
        content.tone = Tone::Neutral;
    };

    switch (entry ? entry->state : State::Stopped) {
    case State::Running: {
        const auto pid = entry->qemuProcess ? entry->qemuProcess->processId() : 0;
        content.status = entry->isHeadless ? i18n("Running headless") : i18n("Running");
        content.tone = Tone::Positive;
        content.statusLinks = u"<a href='copy-pid:%1' style='text-decoration: none;'>PID %1</a>"_s.arg(QString::number(pid));
        content.statusLinksToolTip = i18n("Click to copy PID");
        return;
    }
    case State::Shrinking:
        return busy(i18n("Compacting Disk…"));
    case State::Flattening:
        return busy(i18n("Making Independent…"));
    case State::Encrypting:
        return busy(i18n("Encrypting…"));
    case State::Decrypting:
        return busy(i18n("Decrypting…"));
    case State::Exporting:
        return busy(i18n("Exporting…"));
    case State::Deploying:
        return busy(i18n("Deploying…"));
    case State::Cloning:
        return busy(i18n("Cloning…"));
    default:
        break;
    }

    if (entry && entry->isFrozen()) {
        content.status = i18n("Frozen");
    } else if (entry && entry->linkedSourceMissing) {
        content.status = i18n("Source Missing");
        content.tone = Tone::Negative;
    } else {
        content.status = i18n("Stopped");
    }
}

QPixmap headerIcon(const VMConfig &config, qreal dpr)
{
    const int targetSize = KEMUConst::DetailViewIconSize;
    const int devPx = qRound(targetSize * dpr);

    QPixmap icon;
    const QString svgPath = config.iconSource() == VMConfig::IconSource::IconSet ? config.iconSetPath() : QString();
    if (svgPath.endsWith(u".svg", Qt::CaseInsensitive)) {
        QSvgRenderer renderer(svgPath);
        if (renderer.isValid()) {
            icon = QPixmap(devPx, devPx);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            painter.setRenderHint(QPainter::Antialiasing);
            renderer.render(&painter);
        }
    }
    if (icon.isNull())
        icon = config.icon(targetSize).pixmap(QSize(devPx, devPx));

    // Centered on a square canvas, whatever the aspect ratio.
    QPixmap canvas(devPx, devPx);
    canvas.fill(Qt::transparent);
    if (!icon.isNull()) {
        QImage image = icon.toImage();
        image.setDevicePixelRatio(1.0);
        image = image.scaled(devPx, devPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QPainter painter(&canvas);
        painter.drawImage((devPx - image.width()) / 2, (devPx - image.height()) / 2, image);
    }
    canvas.setDevicePixelRatio(dpr);
    return canvas;
}

// Below the status: what the guest agent reports while it answers, otherwise
// the operating system as configured.
void describeSystem(VmOverview::Content &content, const VMConfig &config, const Context &context)
{
    const QString separator = u"&nbsp;&nbsp;·&nbsp;&nbsp;"_s;
    const QString architecture = VMConfig::toUIString(config.architecture());
    QString system = VMConfig::toUIString(config.osFamily());
    if (!config.distroId().isEmpty() && config.distroId() != u"other"_s)
        system += u" / "_s + context.images.displayName(config.distroId());

    content.system = system.toHtmlEscaped() + separator + architecture.toHtmlEscaped();
    if (!isLive(context.entry))
        return;

    const GuestAgentClient *agent = context.guestAgent;
    if (!agent) {
        content.systemToolTip = config.useGuestAgent() ? i18n("Guest agent: not available for this machine type") : i18n("Guest agent: switched off");
        return;
    }
    switch (agent->status()) {
    case GuestAgentClient::Status::Waiting:
        content.systemToolTip = i18n("Guest agent: not running in the guest");
        return;
    case GuestAgentClient::Status::Syncing:
        content.systemToolTip = i18n("Guest agent: connecting…");
        return;
    case GuestAgentClient::Status::Unresponsive:
        content.systemToolTip = i18n("Guest agent: not responding");
        return;
    case GuestAgentClient::Status::Connected:
        break;
    }

    const GuestAgentClient::GuestInfo info = agent->guestInfo();
    if (info == GuestAgentClient::GuestInfo{})
        return;

    QStringList parts;
    if (!info.hostName.isEmpty())
        parts << info.hostName.toHtmlEscaped();
    if (!info.addresses.isEmpty())
        parts << u"<a href=\"copy-ip:%1\" style=\"text-decoration: none;\">%1</a>"_s.arg(info.addresses.first().toHtmlEscaped());
    if (!info.osName.isEmpty())
        parts << info.osName.toHtmlEscaped();
    parts << architecture.toHtmlEscaped();
    content.system = parts.join(separator);

    QStringList tip;
    tip << (agent->version().isEmpty() ? i18n("Reported by the guest agent") : i18n("Reported by the guest agent %1", agent->version()));
    if (!info.addresses.isEmpty())
        tip << i18n("Click the address to copy it");
    if (info.addresses.size() > 1)
        tip << i18n("Addresses: %1", info.addresses.join(u", "_s));
    tip << i18n("Configured: %1", u"%1 · %2"_s.arg(system, architecture));
    // Plain text: Qt would take a guest's markup for rich text.
    content.systemToolTip = Qt::convertFromPlainText(tip.join(u'\n'));
}

// A disk's usage as share and text.
double usageOf(const QemuImgProcess::ImageInfo &info)
{
    return info.virtualSizeBytes > 0 ? std::clamp(double(info.actualSizeBytes) / double(info.virtualSizeBytes), 0.0, 1.0) : 0.0;
}

QString usedText(const QemuImgProcess::ImageInfo &info)
{
    return i18n("%1 GB used (%2%)", QString::number(info.actualSizeGb(), 'f', 1), QString::number(usageOf(info) * 100, 'f', 0));
}

// The CPU and the memory are compared with the host.
Card cpuFigure(const VMConfig &config)
{
    const int cores = config.cpuCoreCount();
    Card card{u"cpu"_s, KeySpecs::coresText(cores), KeySpecs::cpuModelText(config.cpuModel()), KeySpecs::hostCpusText()};
    card.attention = KeySpecs::hostCpuCount() > 0 && cores > KeySpecs::hostCpuCount();
    card.id = u"cpu"_s;
    return card;
}

Card memoryFigure(const VMConfig &config)
{
    const int mib = config.ramMb();
    Card card{u"memory"_s, KeySpecs::memoryText(mib), i18nc("@label key figure", "Memory"), KeySpecs::hostMemoryText()};
    card.attention = KeySpecs::hostMemoryMib() > 0 && mib > KeySpecs::hostMemoryMib();
    card.id = u"memory"_s;
    return card;
}

Card systemDiskFigure(const VMConfig &config, const Context &context)
{
    const QString path = config.diskPath();
    const QemuImgProcess::ImageInfo info = context.diskInfo(path);
    const bool encrypted = DiskImageCheck::qcow2IsEncrypted(path);
    const QString facts = KeySpecs::diskFacts(config.diskInterface(), encrypted);
    Card card{u"drive-harddisk"_s, i18n("Not available"), i18nc("@label key figure", "System disk"), facts};
    card.muted = !info.isValid;
    card.emblemName = encrypted ? u"object-locked"_s : QString();
    if (info.isValid) {
        // The ring shows the share; the controller only fits the tool tip.
        card.value = KeySpecs::diskSizeText(KeySpecs::gibRoundedUp(info.virtualSizeBytes));
        card.detail = i18n("%1 GB used", QString::number(info.actualSizeGb(), 'f', 1));
        card.usage = usageOf(info);
        card.toolTip = i18nc("@info used space, then controller and state", "%1 · %2", usedText(info), facts);
    }
    card.id = u"disk:0"_s;
    return card;
}

Card chipsetCard(const VMConfig &config)
{
    const VMSpecs::MachineType type = config.machineType();
    Card card{u"computer"_s, KeySpecs::chipsetText(type), i18n("Chipset"), KeySpecs::chipsetDetail(type)};
    card.toolTip = VMConfig::toUIString(type);
    card.id = u"chipset"_s;
    return card;
}

Card bootCard(const VMConfig &config)
{
    Card card{u"security-high"_s,
              VMConfig::firmwareToUIString(config.useUefi(), config.useSecureBoot()),
              i18n("Boot and security"),
              config.useTpm() ? i18n("TPM 2.0") : i18n("No TPM")};
    card.id = u"boot"_s;
    return card;
}

Card displayCard(const VMConfig &config)
{
    QString adapter = VMConfig::toUIString(config.gpuType());
    // Vulkan and the native context only where they take effect, like the
    // video memory below.
    const bool venus = QemuCommandBuilder::usesVenus(config);
    const bool nativeContext = QemuCommandBuilder::usesNativeContext(config);
    if (venus && nativeContext)
        adapter += i18n(" (3D, Native, Vulkan)");
    else if (nativeContext)
        adapter += i18n(" (3D, Native)");
    else if (venus)
        adapter += i18n(" (3D, Vulkan)");
    else if (config.gpu3dAcceleration())
        adapter += i18n(" (3D)");

    // The resolution follows the viewer window, so the card names the
    // graphics memory QEMU uses and the heads. With 3D acceleration, the host
    // GPU provides it; host blobs set how much the guest maps at once.
    QStringList facts;
    const bool virgl = config.gpuType() == VMSpecs::GpuType::Virtio && config.gpu3dAcceleration();
    if (virgl && config.gpuHostBlobs() && QemuCommandBuilder::hostBlobsAvailable()) {
        const int mb = config.gpuHostmemMb();
        facts << (mb < 1024 ? i18nc("@info video memory in MiB", "%1 MiB VRAM", mb) : i18nc("@info video memory in GiB", "%1 GiB VRAM", mb / 1024));
    } else if (virgl) {
        facts << i18nc("@info video memory the host GPU provides as needed", "Automatic VRAM");
    } else {
        const int mb = VMConfig::normalizedVgaMemMb(config.gpuType(), config.gpuMemMb());
        facts << i18nc("@info video memory in MiB", "%1 MiB VRAM", mb);
    }
    facts << i18ncp("@info number of monitors", "%1 monitor", "%1 monitors", config.monitorCount());

    Card card{u"video-display"_s, adapter, i18n("Display"), facts.join(u" · "_s)};
    card.id = u"display"_s;
    return card;
}

Card networkCard(const VMConfig &config, const Context &context)
{
    const bool hasNetwork = config.networkCard() != VMSpecs::NetworkCard::None;
    QStringList facts;
    if (hasNetwork) {
        facts << VMConfig::toUIString(config.networkMode());
        const QString name = config.virtualNetworkName();
        if (config.networkMode() == VMSpecs::NetworkMode::VirtualNetwork && !name.isEmpty()) {
            facts << name;
            if (isLive(context.entry) && context.networks && context.networks->isRunning(name))
                facts << i18np("%1 VM connected", "%1 VMs connected", context.networks->connectedVmCount(name));
        }
        if (!config.portForwards().isEmpty())
            facts << i18np("%1 port forwarded", "%1 ports forwarded", config.portForwards().size());
    }
    Card card{u"network-wired"_s, VMConfig::toUIString(config.networkCard()), i18n("Network"), facts.join(u" · "_s)};
    card.muted = !hasNetwork;
    card.id = u"network"_s;
    return card;
}

Card soundCard(const VMConfig &config)
{
    Card card{u"audio-card"_s, VMConfig::toUIString(config.audioDevice()), i18n("Sound")};
    card.muted = config.audioDevice() == VMSpecs::AudioDevice::None;
    if (config.audioDevice() == VMSpecs::AudioDevice::Sb16) {
        const auto &sb = config.sb16Config();
        card.detail = u"IRQ %1, DMA %2/%3, I/O 0x%4"_s.arg(sb.irq).arg(sb.dma).arg(sb.dma16).arg(sb.iobase, 0, 16);
    }
    card.id = u"sound"_s;
    return card;
}

Card usbCard(const VMConfig &config)
{
    Card card{u"drive-removable-media-usb"_s, VMConfig::toUIString(config.usbController()), i18n("USB")};
    card.muted = config.usbController() == VMSpecs::UsbController::None;
    card.id = u"usb"_s;
    return card;
}

// Media: the image names, the paths as tool tip. As in the media menu, they
// change while the VM is stopped or running.
QList<Card> mediaCards(const VMConfig &config, const VmEntry *entry)
{
    const bool monitorReady = entry && entry->state == VmEntry::State::Running && entry->qmpClient && entry->qmpClient->isConnected();
    const bool canChangeMedia = entry && !entry->isFrozen() && (entry->state == VmEntry::State::Stopped || monitorReady);
    const auto mediaCard = [canChangeMedia](const QString &id, const QString &iconName, const QString &caption, const QString &path, const QString &empty) {
        Card card{iconName, path.isEmpty() ? empty : QFileInfo(path).fileName(), caption};
        card.muted = path.isEmpty();
        QStringList tip{path};
        if (canChangeMedia) {
            card.id = id;
            card.menu = true;
            tip << i18n("Click to change or eject the image, or drop one here.");
        }
        card.toolTip = tip.join(u'\n').trimmed();
        return card;
    };

    QList<Card> cards;
    Card cdrom = mediaCard(u"cdrom"_s, u"media-optical"_s, i18n("CD/DVD"), config.isoPath(), i18n("No disc inserted"));
    cdrom.dropSuffixes = {u"iso"_s};
    cards << cdrom;
    // Only the PC chipsets have a floppy controller.
    if (config.machineType() != VMSpecs::MachineType::Q35) {
        Card floppy = mediaCard(u"floppy"_s, u"media-floppy"_s, i18n("Floppy"), config.floppyPath(), i18n("No disk inserted"));
        floppy.dropSuffixes = {u"img"_s, u"ima"_s, u"flp"_s, u"vfd"_s};
        cards << floppy;
    }
    return cards;
}

Card extraDiskCard(const DiskConfig &disk, qsizetype index, const Context &context)
{
    const QString path = context.vmDir.absoluteFilePath(disk.fileName);
    const QemuImgProcess::ImageInfo info = context.diskInfo(path);
    const bool encrypted = DiskImageCheck::qcow2IsEncrypted(path);
    const QString facts = KeySpecs::diskFacts(disk.diskInterface, encrypted);
    Card card{u"drive-harddisk"_s, disk.label.isEmpty() ? i18n("Hard Disk %1", index + 2) : disk.label};
    card.emblemName = encrypted ? u"object-locked"_s : QString();
    if (info.isValid) {
        card.caption = i18n("%1 GB, %2", QString::number(info.virtualSizeGb(), 'f', 1), facts);
        card.detail = usedText(info);
        card.usage = usageOf(info);
    } else {
        card.caption = facts;
        card.detail = i18n("Not available");
        card.attention = true;
    }
    card.id = u"disk:%1"_s.arg(index + 1);
    return card;
}

// Wide cards for facts with much text.
QList<Card> wideCards(const VMConfig &config, const Context &context)
{
    QList<Card> cards;
    const QList<DiskConfig> extraDisks = config.extraDisks();
    for (qsizetype i = 0; i < extraDisks.size(); ++i)
        cards << extraDiskCard(extraDisks.at(i), i, context);

    const VmEntry *entry = context.entry;
    if (entry && entry->isFrozen()) {
        cards << Card{u"object-locked"_s, i18n("Linked Clones"), i18n("Frozen, used by %1", entry->linkedClones.join(u", "_s))};
    } else if (config.isLinkedClone()) {
        const bool missing = entry && entry->linkedSourceMissing;
        const QString source = config.linkedSourceName();
        Card card{u"insert-link"_s, i18n("Linked Clone"), missing ? i18n("Based on %1 (missing)", source) : i18n("Based on %1", source)};
        card.attention = missing;
        cards << card;
    }

    if (!config.sharedPath().isEmpty()) {
        const QString protocol = config.osFamily() == VMSpecs::OsFamily::Windows ? i18n("virtio-fs") : i18n("9p (VirtFS)");
        const QString tag = config.sharedName().isEmpty() ? u"share"_s : config.sharedName();
        Card card{u"folder-network"_s, config.sharedPath(), i18n("Shared folder"), i18n("%1, Tag: %2", protocol, tag)};
        card.id = u"shared-folder"_s;
        card.toolTip = config.sharedPath();
        cards << card;
    }

    if (!config.portForwards().isEmpty()) {
        QStringList rules;
        for (const auto &rule : config.portForwards())
            rules << u"%1 %2 → %3"_s.arg(VMConfig::toString(rule.protocol).toUpper()).arg(rule.hostPort).arg(rule.guestPort);
        Card card{u"network-connect"_s, rules.join(u", "_s), i18n("Port Forwarding")};
        card.toolTip = rules.join(u'\n');
        card.id = u"port-forwarding"_s;
        cards << card;
    }
    return cards;
}

// A card with an id and no menu leads to its setting. A busy or frozen VM
// shows the settings read-only, so the hint says so.
void addSettingsHints(VmOverview::Content &content, const VmEntry *entry)
{
    const bool readOnly = entry && (entry->isFrozen() || entry->state != VmEntry::State::Stopped);
    const QString hint = readOnly ? i18n("Click to show it in the VM settings.") : i18n("Click to change it in the VM settings.");
    const auto addHint = [&hint](Card &card) {
        if (card.id.isEmpty() || card.menu)
            return;
        card.toolTip = card.toolTip.isEmpty() ? hint : card.toolTip + u'\n' + hint;
    };
    for (Card *card : {&content.cpu, &content.memory, &content.systemDisk})
        addHint(*card);
    for (QList<Card> *cards : {&content.hardware, &content.media, &content.wide}) {
        for (Card &card : *cards)
            addHint(card);
    }
}
}

VmOverview::Content VmOverviewContent::describe(const VMConfig &config, const Context &context)
{
    VmOverview::Content content;
    content.name = config.name();
    content.icon = headerIcon(config, context.devicePixelRatio);
    describeState(content, context.entry);
    describeSystem(content, config, context);

    content.cpu = cpuFigure(config);
    content.memory = memoryFigure(config);
    content.systemDisk = systemDiskFigure(config, context);
    // What the guest sees, the platform first.
    content.hardware = {chipsetCard(config), bootCard(config), displayCard(config), networkCard(config, context), soundCard(config), usbCard(config)};
    content.media = mediaCards(config, context.entry);
    content.wide = wideCards(config, context);
    addSettingsHints(content, context.entry);
    return content;
}
