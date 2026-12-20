/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Writes the seed inputs of the ovfparse target and its dictionary, the same
// on every run: the parser's test descriptors and manifests, as hypervisors
// export them, and the words the parser looks for.
//
// Usage: fuzz_makeseeds <directory>
// Writes <directory>/ovfparse/<name> and <directory>/ovf.dict.

#include <QDir>
#include <QFile>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace
{
bool write(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size())
        return true;
    std::fprintf(stderr, "cannot write %s\n", qPrintable(path));
    return false;
}

// One dictionary line, as libFuzzer reads it.
QByteArray entry(const QByteArray &word)
{
    QByteArray line = "\"";
    for (const char c : word) {
        if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\')
            line += c;
        else
            line += "\\x" + QByteArray::number(quint8(c), 16).rightJustified(2, '0');
    }
    line += "\"\n";
    return line;
}

QByteArray dictionary()
{
    static const char *const words[] = {
        // Namespaces
        "http://schemas.dmtf.org/ovf/envelope/1",
        "http://schemas.dmtf.org/ovf/envelope/2",
        "http://www.w3.org/2001/XMLSchema-instance",
        "http://www.vmware.com/schema/ovf",
        "http://www.virtualbox.org/ovf/machine",
        "http://schemas.dmtf.org/wbem/wscim/1/cim-schema/2/CIM_ResourceAllocationSettingData",
        "xmlns=",
        "xmlns:ovf=",
        "xmlns:rasd=",
        "xmlns:xsi=",
        "xmlns:vmw=",
        "xmlns:vbox=",
        // Structure
        "<?xml version=\"1.0\"?>",
        "<Envelope",
        "</Envelope>",
        "<References>",
        "<File",
        "<DiskSection>",
        "<Disk",
        "<VirtualSystemCollection",
        "<VirtualSystem",
        "</VirtualSystem>",
        "<Name>",
        "<Info>",
        "<OperatingSystemSection",
        "<Description>",
        "<vbox:OSType>",
        "<EulaSection>",
        "<License>",
        "<AnnotationSection>",
        "<Annotation>",
        "<VirtualHardwareSection>",
        "<Item>",
        "</Item>",
        "<StorageItem>",
        "<EthernetPortItem>",
        "<vmw:Config",
        "<vmw:ExtraConfig",
        "<vbox:Machine",
        "<Firmware",
        "<Adapter",
        "<Section xsi:type=\"ovf:DiskSection_Type\">",
        "<Content xsi:type=\"ovf:VirtualSystem_Type\">",
        // Hardware items
        "<rasd:ResourceType>",
        "<rasd:VirtualQuantity>",
        "<rasd:AllocationUnits>",
        "<rasd:InstanceID>",
        "<rasd:InstanceId>",
        "<rasd:ResourceSubType>",
        "<rasd:Address>",
        "<rasd:MACAddress>",
        "<rasd:AddressOnParent>",
        "<rasd:HostResource>",
        "<rasd:Parent>",
        ">3<",
        ">4<",
        ">5<",
        ">6<",
        ">10<",
        ">17<",
        ">20<",
        // Attributes and values
        "ovf:id=",
        "ovf:href=",
        "ovf:compression=\"gzip\"",
        "ovf:chunkSize=",
        "ovf:diskId=",
        "ovf:fileRef=",
        "ovf:capacity=",
        "ovf:capacityAllocationUnits=",
        "vmw:osType=",
        "vmw:key=",
        "vmw:value=",
        "OSType=",
        "type=\"EFI\"",
        "enabled=\"true\"",
        "MACAddress=",
        "firmware",
        "efi",
        "bootOptions.efiSecureBootEnabled",
        "uefi.secureBoot.enabled",
        "ovf:/disk/",
        "ovf://disk/",
        "/disk/",
        "ovf:/file/",
        ".nvram",
        ".iso",
        "nvme",
        "ahci",
        "sata",
        "52:54:00:12:34:56",
        "52-54-00-12-34-56",
        // Units
        "byte",
        "byte * 2^",
        "byte * 10^",
        "bytes",
        "KiloBytes",
        "MegaBytes",
        "GigaBytes",
        "TeraBytes",
        "MiB",
        "GB",
        // XML itself
        "<!DOCTYPE",
        "<!ENTITY",
        "&#",
        "<![CDATA[",
        // Manifests
        "SHA1(",
        "SHA256(",
        "SHA512(",
        ")= ",
    };

    QByteArray dict = "# The words of OVF descriptors and manifests.\n";
    for (const char *word : words)
        dict += entry(word);
    return dict;
}
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <directory>\n", argv[0]);
        return 2;
    }
    const QString root = QFile::decodeName(argv[1]);
    const QString seeds = root + u"/ovfparse"_s;
    if (!QDir().mkpath(seeds)) {
        std::fprintf(stderr, "cannot create %s\n", qPrintable(seeds));
        return 1;
    }

    const QDir data(QString::fromUtf8(KEMU_OVF_FUZZ_DATA));
    const QFileInfoList files = data.entryInfoList({u"*.ovf"_s, u"*.mf"_s}, QDir::Files, QDir::Name);
    if (files.isEmpty()) {
        std::fprintf(stderr, "no descriptors in %s\n", KEMU_OVF_FUZZ_DATA);
        return 1;
    }

    bool ok = true;
    for (const QFileInfo &info : files) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly)) {
            std::fprintf(stderr, "cannot read %s\n", qPrintable(info.filePath()));
            ok = false;
            continue;
        }
        ok = write(seeds + u'/' + info.fileName(), file.readAll()) && ok;
    }
    ok = write(root + u"/ovf.dict"_s, dictionary()) && ok;
    return ok ? 0 : 1;
}
