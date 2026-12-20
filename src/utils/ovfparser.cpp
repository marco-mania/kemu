/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ovfparser.h"

#include <QFile>
#include <QHash>
#include <QIODevice>
#include <QRegularExpression>
#include <QStringList>
#include <QXmlStreamReader>

#include <algorithm>
#include <limits>

using namespace Qt::StringLiterals;

namespace
{

constexpr qint64 kMaxBytes = std::numeric_limits<qint64>::max();

const QString kOvf1Ns = u"http://schemas.dmtf.org/ovf/envelope/1"_s;
const QString kOvf2Ns = u"http://schemas.dmtf.org/ovf/envelope/2"_s;
const QString kXsiNs = u"http://www.w3.org/2001/XMLSchema-instance"_s;
// Two widespread vendor extensions: key/value configuration entries and a
// complete machine section. The URIs are format identifiers.
const QString kConfigExtNs = u"http://www.vmware.com/schema/ovf"_s;
const QString kMachineExtNs = u"http://www.virtualbox.org/ovf/machine"_s;

// Namespace-aware lookup with fallbacks for descriptors that bind the OVF
// namespace to the "ovf" prefix only loosely or not at all.
QString ovfAttr(const QXmlStreamReader &xml, const QString &name)
{
    const QXmlStreamAttributes attrs = xml.attributes();
    for (const QString &ns : {kOvf1Ns, kOvf2Ns}) {
        if (attrs.hasAttribute(ns, name))
            return attrs.value(ns, name).toString();
    }
    if (attrs.hasAttribute(u"ovf:"_s + name))
        return attrs.value(u"ovf:"_s + name).toString();
    return attrs.value(name).toString();
}

// Collects the children of one hardware item so that element order does not
// matter. The CIM schema sorts them alphabetically, which puts
// AllocationUnits before ResourceType.
QHash<QString, QString> readItem(QXmlStreamReader &xml)
{
    const QString element = xml.name().toString();
    QHash<QString, QString> fields;

    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isEndElement() && xml.name() == element)
            break;
        if (xml.isStartElement()) {
            // OVF 0.9 and a few exporters spell it "InstanceId".
            QString key = xml.name().toString();
            if (key == u"InstanceId"_s)
                key = u"InstanceID"_s;
            fields.insert(key, xml.readElementText().trimmed());
        }
    }

    return fields;
}

static bool isHexDigit(QChar c)
{
    const ushort u = c.unicode();
    return (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f') || (u >= u'A' && u <= u'F');
}

QString normalizeMac(QStringView mac)
{
    // First pass: collect hex digits, dropping ':' and '-';
    // anything else makes the address invalid
    QString hex;
    hex.reserve(12);
    for (const QChar c : mac) {
        if (c == u':' || c == u'-')
            continue;
        if (!isHexDigit(c))
            return {};
        hex.append(c);
    }

    if (hex.size() != 12)
        return {};

    // Second pass: re-insert colons every two characters
    QString out;
    out.reserve(17);
    for (int i = 0; i < 12; ++i) {
        if (i > 0 && i % 2 == 0)
            out.append(u':');
        out.append(hex.at(i).toLower());
    }
    return out;
}

// base^exponent, or 0 on overflow.
qint64 checkedPower(qint64 base, int exponent)
{
    qint64 result = 1;
    for (int i = 0; i < exponent; ++i) {
        if (result > kMaxBytes / base)
            return 0;
        result *= base;
    }
    return result;
}

qint64 unitBytes(const QString &units, qint64 defaultUnitBytes)
{
    static const QRegularExpression programmaticRx(uR"(^byte\s*(?:\*\s*(\d+)\s*(?:\^\s*(\d+))?)?$)"_s, QRegularExpression::CaseInsensitiveOption);

    const QString u = units.trimmed();
    if (u.isEmpty())
        return defaultUnitBytes;

    const QRegularExpressionMatch m = programmaticRx.match(u);
    if (m.hasMatch()) {
        if (!m.hasCaptured(1))
            return 1;
        const qint64 base = m.captured(1).toLongLong();
        bool exponentFits = true;
        const int exponent = m.hasCaptured(2) ? m.captured(2).toInt(&exponentFits) : 1;
        return base > 0 && exponentFits && exponent <= 64 ? checkedPower(base, exponent) : 0;
    }

    // Textual units are binary in practice: exports write "MegaBytes" for
    // MiB, and "GB" in hand-written descriptors means GiB.
    const QString lower = u.toLower();
    if (lower == u"bytes"_s)
        return 1;
    if (lower.startsWith(u"kilo"_s) || lower == u"kb"_s || lower == u"kib"_s)
        return 1LL << 10;
    if (lower.startsWith(u"mega"_s) || lower == u"mb"_s || lower == u"mib"_s)
        return 1LL << 20;
    if (lower.startsWith(u"giga"_s) || lower == u"gb"_s || lower == u"gib"_s)
        return 1LL << 30;
    if (lower.startsWith(u"tera"_s) || lower == u"tb"_s || lower == u"tib"_s)
        return 1LL << 40;
    return defaultUnitBytes;
}

struct FileRef {
    QString href;
    QString compression;
    qint64 chunkSize = 0;
};

struct DiskRef {
    QString diskId;
    QString fileRef;
    qint64 capacityBytes = 0;
};

OvfStorageBus busFor(int resourceType, const QString &subType)
{
    const QString lower = subType.toLower();
    switch (resourceType) {
    case 5:
        return OvfStorageBus::Ide;
    case 6:
        return OvfStorageBus::Scsi;
    case 20:
        if (lower.contains(u"nvme"_s))
            return OvfStorageBus::Nvme;
        if (lower.contains(u"ahci"_s) || lower.contains(u"sata"_s))
            return OvfStorageBus::Sata;
        return OvfStorageBus::Unknown;
    default:
        return OvfStorageBus::Unknown;
    }
}

struct Controller {
    QString instanceId;
    OvfStorageBus bus = OvfStorageBus::Unknown;
};

struct Attachment {
    QString hostResource;
    QString parent;
    int address = std::numeric_limits<int>::max();
};
}

std::optional<OvfDescriptor> OvfParser::parseFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    return parse(&file);
}

std::optional<OvfDescriptor> OvfParser::parse(QIODevice *device)
{
    QXmlStreamReader xml(device);

    OvfDescriptor result;
    QString systemId;
    QHash<QString, FileRef> files;
    QStringList fileOrder;
    QList<DiskRef> diskSection;
    QList<Controller> controllers; // document order
    QList<Attachment> attachments;
    QStringList machineSectionMacs; // enabled adapters of the machine section

    // Only the first VirtualSystem counts; a VirtualSystemCollection would
    // otherwise mix the hardware of all its machines.
    QStringList stack;
    qsizetype systemDepth = -1;
    qsizetype otherSystemDepth = -1; // inside a VirtualSystem other than the first
    qsizetype machineSectionDepth = -1;

    while (!xml.atEnd()) {
        xml.readNext();

        if (xml.isEndElement()) {
            if (stack.size() == systemDepth + 1)
                systemDepth = -2; // first system done
            if (stack.size() == otherSystemDepth + 1)
                otherSystemDepth = -1;
            if (stack.size() == machineSectionDepth + 1)
                machineSectionDepth = -1;
            stack.removeLast();
            continue;
        }
        if (!xml.isStartElement())
            continue;

        const QStringView ns = xml.namespaceUri();
        const QXmlStreamAttributes attrs = xml.attributes();
        QString element = xml.name().toString();
        // OVF 0.9 writes <Section xsi:type="ovf:DiskSection_Type"> and
        // <Content xsi:type="ovf:VirtualSystem_Type"> where later versions
        // have DiskSection and VirtualSystem.
        if (element == u"Section"_s || element == u"Content"_s) {
            const QString type = attrs.value(kXsiNs, u"type"_s).toString();
            const QString name = type.mid(type.indexOf(u':') + 1);
            if (name.endsWith(u"_Type"_s))
                element = name.chopped(5);
        }
        const bool inSystem = systemDepth >= 0 && stack.size() > systemDepth;
        const bool inMachineSection = machineSectionDepth >= 0 && stack.size() > machineSectionDepth;
        const QString parent = stack.isEmpty() ? QString() : stack.last();

        if (element == u"VirtualSystem") {
            ++result.virtualSystemCount;
            if (systemDepth == -1) {
                systemDepth = stack.size();
                systemId = ovfAttr(xml, u"id"_s);
            } else if (otherSystemDepth == -1) {
                otherSystemDepth = stack.size();
            }

        } else if (element == u"Name" && inSystem && stack.size() == systemDepth + 1) {
            const QString text = xml.readElementText().simplified();
            if (!text.isEmpty())
                result.name = text;
            continue; // readElementText() consumed the end element

        } else if (element == u"File") {
            const QString id = ovfAttr(xml, u"id"_s);
            const QString href = ovfAttr(xml, u"href"_s);
            if (!href.isEmpty() && !files.contains(id)) {
                files.insert(id, {href, ovfAttr(xml, u"compression"_s), ovfAttr(xml, u"chunkSize"_s).toLongLong()});
                fileOrder << id;
            }

        } else if (element == u"Disk") {
            const qint64 capacity = ovfAttr(xml, u"capacity"_s).trimmed().toLongLong();
            diskSection.append(
                {ovfAttr(xml, u"diskId"_s), ovfAttr(xml, u"fileRef"_s), quantityToBytes(capacity, ovfAttr(xml, u"capacityAllocationUnits"_s), 1)});

        } else if (inSystem && element == u"OperatingSystemSection") {
            result.osId = ovfAttr(xml, u"id"_s).toInt();
            result.osType = attrs.value(kConfigExtNs, u"osType"_s).toString();

        } else if (inSystem && parent == u"OperatingSystemSection" && (element == u"Description" || (element == u"OSType" && ns == kMachineExtNs))) {
            const QString text = xml.readElementText().simplified();
            if (element == u"Description")
                result.osDescription = text;
            else if (!text.isEmpty())
                result.osType = text;
            continue;

        } else if (parent == u"EulaSection" && element == u"License" && otherSystemDepth == -1) {
            // Those of the first system and of the envelope or collection
            // around it.
            const QString text = xml.readElementText().trimmed();
            if (!text.isEmpty() && !result.licenses.contains(text))
                result.licenses << text;
            continue;

        } else if (inSystem && parent == u"AnnotationSection" && element == u"Annotation") {
            result.annotation = xml.readElementText().trimmed();
            continue;

        } else if (inSystem && (element == u"Config" || element == u"ExtraConfig") && ns == kConfigExtNs) {
            // Config carries API properties, ExtraConfig raw configuration
            // keys; exports use either.
            const QString key = attrs.value(kConfigExtNs, u"key"_s).toString();
            const QString value = attrs.value(kConfigExtNs, u"value"_s).toString().toLower();
            if (key == u"firmware"_s)
                result.firmware = value == u"efi"_s ? OvfFirmware::Efi : OvfFirmware::Bios;
            else if (key == u"bootOptions.efiSecureBootEnabled"_s || key == u"uefi.secureBoot.enabled"_s)
                result.secureBoot = value == u"true"_s;

        } else if (inSystem && element == u"Machine" && ns == kMachineExtNs) {
            machineSectionDepth = stack.size();
            if (result.osType.isEmpty())
                result.osType = attrs.value(u"OSType"_s).toString();

        } else if (inMachineSection && element == u"Firmware") {
            // BIOS, EFI, EFI32, EFI64, EFIDUAL
            result.firmware = attrs.value(u"type"_s).startsWith(u"EFI"_s, Qt::CaseInsensitive) ? OvfFirmware::Efi : OvfFirmware::Bios;

        } else if (inMachineSection && element == u"Adapter") {
            if (attrs.value(u"enabled"_s) == u"true"_s)
                machineSectionMacs << normalizeMac(attrs.value(u"MACAddress"_s).toString());

        } else if (inSystem && (element == u"Item" || element == u"StorageItem" || element == u"EthernetPortItem")) {
            const QHash<QString, QString> item = readItem(xml);

            switch (item.value(u"ResourceType"_s).toInt()) {
            case 3:
                result.cpuCount = item.value(u"VirtualQuantity"_s).toInt();
                break;

            case 4:
                // Default to MiB, the common OVF case, when units are absent.
                result.memoryBytes = quantityToBytes(item.value(u"VirtualQuantity"_s).toLongLong(), item.value(u"AllocationUnits"_s), 1LL << 20);
                break;

            case 5: // IDE
            case 6: // SCSI
            case 20: { // other storage: SATA, NVMe
                const int type = item.value(u"ResourceType"_s).toInt();
                controllers.append({item.value(u"InstanceID"_s), busFor(type, item.value(u"ResourceSubType"_s))});
                break;
            }

            case 10: {
                // OVF carries the MAC in rasd:Address; rasd:MACAddress is a
                // non-standard extension some tools emit.
                QString raw = item.value(u"Address"_s);
                if (raw.isEmpty())
                    raw = item.value(u"MACAddress"_s);
                result.networkAdapters.append({item.value(u"ResourceSubType"_s), normalizeMac(raw)});
                break;
            }

            case 17: { // disk drive
                bool ok = false;
                const int address = item.value(u"AddressOnParent"_s).toInt(&ok);
                attachments.append({item.value(u"HostResource"_s), item.value(u"Parent"_s), ok ? address : std::numeric_limits<int>::max()});
                break;
            }

            default:
                break;
            }
            continue; // readItem() consumed the end element
        }

        stack << element;
    }

    if (xml.hasError() || result.virtualSystemCount == 0)
        return std::nullopt;

    if (result.name.isEmpty())
        result.name = systemId.simplified();

    // Some exporters keep the MAC addresses in their machine section only.
    for (qsizetype i = 0; i < result.networkAdapters.size() && i < machineSectionMacs.size(); ++i) {
        if (result.networkAdapters[i].macAddress.isEmpty())
            result.networkAdapters[i].macAddress = machineSectionMacs.at(i);
    }

    const auto diskFor = [&files](const DiskRef &ref, OvfStorageBus bus) -> std::optional<OvfDisk> {
        if (ref.fileRef.isEmpty())
            return OvfDisk{{}, ref.capacityBytes, {}, 0, bus};
        const auto it = files.constFind(ref.fileRef);
        // Some exporters list the NVRAM file of a UEFI machine like a disk.
        if (it == files.constEnd() || it->href.endsWith(u".nvram"_s, Qt::CaseInsensitive))
            return std::nullopt;
        return OvfDisk{it->href, ref.capacityBytes, it->compression, it->chunkSize, bus};
    };

    const auto controllerIndex = [&controllers](const QString &instanceId) {
        for (qsizetype i = 0; i < controllers.size(); ++i) {
            if (controllers.at(i).instanceId == instanceId)
                return i;
        }
        return controllers.size();
    };

    // There is no boot order in OVF 1.x: the first disk on the first
    // controller is what a BIOS boots from.
    std::stable_sort(attachments.begin(), attachments.end(), [&controllerIndex](const Attachment &a, const Attachment &b) {
        return std::pair(controllerIndex(a.parent), a.address) < std::pair(controllerIndex(b.parent), b.address);
    });

    // "ovf:/disk/id", "/disk/id" and the "ovf://disk/id" of the 0.9 days.
    static const QRegularExpression hostResourceRx(u"^(?:ovf:/?)?/(disk|file)/(.+)$"_s);
    QStringList attached;
    for (const Attachment &a : std::as_const(attachments)) {
        const QRegularExpressionMatch m = hostResourceRx.match(a.hostResource);
        if (!m.hasMatch() || attached.contains(a.hostResource))
            continue;
        attached << a.hostResource;

        const qsizetype controller = controllerIndex(a.parent);
        const OvfStorageBus bus = controller < controllers.size() ? controllers.at(controller).bus : OvfStorageBus::Unknown;

        if (m.captured(1) == u"file"_s) {
            const auto it = files.constFind(m.captured(2));
            if (it != files.constEnd())
                result.disks.append({it->href, 0, it->compression, it->chunkSize, bus});
            continue;
        }
        for (const DiskRef &ref : std::as_const(diskSection)) {
            if (ref.diskId == m.captured(2)) {
                if (const auto disk = diskFor(ref, bus))
                    result.disks.append(*disk);
                break;
            }
        }
    }

    // Descriptors without disk items: fall back to the DiskSection.
    if (attachments.isEmpty()) {
        for (const DiskRef &ref : std::as_const(diskSection)) {
            if (const auto disk = diskFor(ref, OvfStorageBus::Unknown))
                result.disks.append(*disk);
        }
    }

    // No DiskSection at all: the first referenced file that is not an
    // installation medium or an NVRAM blob.
    if (diskSection.isEmpty() && result.disks.isEmpty()) {
        for (const QString &id : std::as_const(fileOrder)) {
            const FileRef &file = files[id];
            if (!file.href.endsWith(u".iso"_s, Qt::CaseInsensitive) && !file.href.endsWith(u".nvram"_s, Qt::CaseInsensitive)) {
                result.disks.append({file.href, 0, file.compression, file.chunkSize});
                break;
            }
        }
    }

    return result;
}

std::optional<QList<OvfManifestEntry>> OvfParser::parseManifest(QIODevice *device)
{
    static const QRegularExpression lineRx(uR"(^(SHA1|SHA256|SHA512)\s*\((.+)\)\s*=\s*([0-9a-fA-F]+)$)"_s);
    static const QHash<QString, std::pair<QCryptographicHash::Algorithm, int>> algorithms = {
        {u"SHA1"_s, {QCryptographicHash::Sha1, 40}},
        {u"SHA256"_s, {QCryptographicHash::Sha256, 64}},
        {u"SHA512"_s, {QCryptographicHash::Sha512, 128}},
    };

    QList<OvfManifestEntry> entries;
    // Manifests are tiny; anything bigger is not one.
    const QByteArray data = device->read(1 << 20);
    if (!device->atEnd())
        return std::nullopt;

    for (const QByteArray &rawLine : data.split('\n')) {
        const QString line = QString::fromUtf8(rawLine).trimmed();
        if (line.isEmpty())
            continue;
        const QRegularExpressionMatch m = lineRx.match(line);
        if (!m.hasMatch())
            return std::nullopt;
        const auto [algorithm, length] = algorithms.value(m.captured(1));
        if (m.captured(3).size() != length)
            return std::nullopt;
        entries.append({m.captured(2), algorithm, m.captured(3).toLower().toLatin1()});
    }
    return entries;
}

qint64 OvfParser::quantityToBytes(qint64 quantity, const QString &units, qint64 defaultUnitBytes)
{
    if (quantity <= 0)
        return 0;

    const qint64 unit = unitBytes(units, defaultUnitBytes);
    if (unit <= 0 || quantity > kMaxBytes / unit)
        return 0;
    return quantity * unit;
}
