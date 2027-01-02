/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settingsdialog.h"

#include <QStyle>
#include <QSysInfo>
#include <QTimer>

#include <KColorScheme>
#include <KMessageWidget>

#include "const.h"
#include "dialogs/networkdialog.h"
#include "dialogs/templatessettingspage.h"
#include "utils/guestlocales.h"
#include "utils/qemucapabilities.h"
#include "utils/sandboxcapabilities.h"
#include "utils/utils.h"
#include "utils/vmconfig.h"
#include "utils/vmstorepaths.h"
#include "widgets/contextualhelp.h"
#include "widgets/inlinemessage.h"
#include "widgets/statuslist.h"

SettingsDialog::SettingsDialog(QWidget *parent)
    : KPageDialog(parent)
{
    setWindowTitle(i18n("Settings"));
    setFaceType(KPageDialog::List);
    resize(750, 500);

    setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    button(QDialogButtonBox::Ok)->setText(i18n("Save"));
    button(QDialogButtonBox::Ok)->setIcon(QIcon::fromTheme(u"document-save"_s));

    setupAppearancePage();
    setupGeneralPage();
    setupDisplayPage();
    setupAutomatedDeployPage();
    setupTemplatesPage();
    setupVirtualNetworksPage();
    setupSystemPage();
}

void SettingsDialog::setPage(Page page)
{
    if (m_pages.contains(page))
        setCurrentPage(m_pages.value(page));

    static const QMap<Page, int> systemTabs{{Firmware, 0}, {Executables, 1}, {QemuSandbox, 2}, {Capabilities, 3}};
    if (m_systemTabs && systemTabs.contains(page))
        m_systemTabs->setCurrentIndex(systemTabs.value(page));
}

void SettingsDialog::importTemplatePackage(const QString &path)
{
    setPage(Templates);
    // Queued: the questions it may ask belong over the open dialog.
    QTimer::singleShot(0, m_templatesPage, [page = m_templatesPage, path] {
        page->importPackage(path);
    });
}

void SettingsDialog::setupAppearancePage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    trayIconCheck = new QCheckBox(i18n("Enable system tray icon"));
    trayIconCheck->setChecked(systemTrayIconEnabled());
    layout->addLayout(ContextualHelp::beside(trayIconCheck,
                                             i18n("Shows KEMU in the system tray, with the running virtual machines and the ones to start. "
                                                  "Closing the main window then keeps KEMU running in the tray; <b>Quit</b> ends it.")));

    startMinimizedCheck = new QCheckBox(i18n("Start minimized to tray"));
    startMinimizedCheck->setToolTip(i18n("KEMU starts with only its tray icon, without showing the main window."));
    startMinimizedCheck->setChecked(startMinimizedToTray());
    // Indented under the box it depends on, aligned with its label.
    auto *indented = new QHBoxLayout;
    indented->addSpacing(style()->pixelMetric(QStyle::PM_IndicatorWidth) + style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing));
    indented->addWidget(startMinimizedCheck);
    layout->addLayout(indented);

    const auto updateStartMinimized = [this]() {
        startMinimizedCheck->setEnabled(trayIconCheck->isChecked());
    };
    connect(trayIconCheck, &QCheckBox::toggled, this, updateStartMinimized);
    updateStartMinimized();

    perfMonitorCheck = new QCheckBox(i18n("Show performance monitor (CPU, RAM, I/O)"));
    perfMonitorCheck->setChecked(isPerformanceMonitorEnabled());
    layout->addWidget(perfMonitorCheck);

    layout->addStretch();

    auto *item = addPage(page, i18n("Appearance"));
    item->setIcon(QIcon::fromTheme(u"preferences-desktop-theme-global"_s));
    m_pages[Appearance] = item;
}

void SettingsDialog::setupGeneralPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    layout->addWidget(new QLabel(i18n("Storage location for virtual machines:")));

    auto *row = new QHBoxLayout;
    pathEdit = new QLineEdit;
    pathEdit->setText(getVmBasePath());
    auto *btn = new QPushButton(QIcon::fromTheme(u"document-open"_s), {});
    connect(btn, &QPushButton::clicked, this, &SettingsDialog::browseVmDir);
    // Shown inside the field, like a clear button, while another folder is set.
    QAction *resetAction = pathEdit->addAction(QIcon::fromTheme(u"edit-undo"_s), QLineEdit::TrailingPosition);
    resetAction->setToolTip(i18n("Reset to the default location (%1)", defaultVmBasePath()));
    connect(resetAction, &QAction::triggered, this, [this]() {
        pathEdit->setText(defaultVmBasePath());
    });
    const auto updateResetAction = [this, resetAction]() {
        resetAction->setVisible(VmStorePaths::storePathFromInput(pathEdit->text(), QDir::homePath()) != defaultVmBasePath());
    };
    connect(pathEdit, &QLineEdit::textChanged, this, updateResetAction);
    updateResetAction();
    row->addWidget(pathEdit);
    row->addWidget(btn);
    layout->addLayout(row);

    auto *line = new QFrame(this);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);

    layout->addWidget(line);

    cloneRegenerateMacCheck = new QCheckBox(i18n("Regenerate MAC address when cloning a VM"));
    cloneRegenerateMacCheck->setChecked(cloneRegenerateMac());
    layout->addLayout(ContextualHelp::beside(cloneRegenerateMacCheck,
                                             i18n("When <b>enabled</b>, a cloned VM always receives a new random MAC "
                                                  "address. "
                                                  "If the source VM has an explicit MAC, a dialog lets you choose a "
                                                  "replacement. When <b>disabled</b>, the MAC is copied as-is.")));

    importRegenerateMacCheck = new QCheckBox(i18n("Regenerate MAC address when importing a VM"));
    importRegenerateMacCheck->setChecked(importRegenerateMac());
    layout->addLayout(ContextualHelp::beside(importRegenerateMacCheck,
                                             i18n("When <b>enabled</b>, imported VMs always receive a new MAC address. "
                                                  "This prevents address conflicts when running the original and "
                                                  "the imported copy on the same network.\n"
                                                  "When <b>disabled</b>, the original MAC address is preserved, which "
                                                  "maintains DHCP leases and static IP assignments.")));

    layout->addStretch();

    auto *item = addPage(page, i18n("Virtual Machines"));
    item->setIcon(QIcon::fromTheme(u"computer"_s));
    m_pages[General] = item;
}

QWidget *SettingsDialog::createFirmwareTab()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    ovmfAutoCheck = new QCheckBox(i18n("Search for UEFI firmware automatically"));
    ovmfAutoCheck->setToolTip(i18n("Uses the firmware your distribution describes for QEMU, or looks in the usual OVMF locations."));
    ovmfAutoCheck->setChecked(Utils::configuredOvmfDir().isEmpty());
    layout->addWidget(ovmfAutoCheck);

    // Indented under the box it depends on, aligned with its label.
    auto *row = new QHBoxLayout;
    row->addSpacing(style()->pixelMetric(QStyle::PM_IndicatorWidth) + style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing));
    auto *dirLabel = new QLabel(i18n("Firmware directory:"));
    ovmfEdit = new QLineEdit;
    ovmfEdit->setText(getOvmfPath());
    dirLabel->setBuddy(ovmfEdit);
    auto *btn = new QPushButton(QIcon::fromTheme(u"document-open"_s), {});
    connect(btn, &QPushButton::clicked, this, &SettingsDialog::browseOvmfDir);
    row->addWidget(dirLabel);
    row->addWidget(ovmfEdit);
    row->addWidget(btn);
    layout->addLayout(row);

    // Greyed out, the directory stays, so unticking the box brings it back.
    const auto updateDirRow = [this, dirLabel, btn]() {
        const bool custom = !ovmfAutoCheck->isChecked();
        dirLabel->setEnabled(custom);
        ovmfEdit->setEnabled(custom);
        btn->setEnabled(custom);
    };
    connect(ovmfAutoCheck, &QCheckBox::toggled, this, updateDirRow);
    updateDirRow();

    // What VMs will boot with, as the path is typed.
    m_firmwareList = new StatusList;
    layout->addWidget(m_firmwareList, 1);
    connect(ovmfEdit, &QLineEdit::textChanged, this, &SettingsDialog::updateFirmwareStatus);
    connect(ovmfAutoCheck, &QCheckBox::toggled, this, &SettingsDialog::updateFirmwareStatus);
    updateFirmwareStatus();

    return page;
}

void SettingsDialog::updateFirmwareStatus()
{
    using Status = StatusList::Status;
    const auto withPaths = [](StatusList::Item item, const Utils::OvmfPaths &firmware) {
        item.details = {{i18nc("@label UEFI firmware image", "code"), firmware.codePath},
                        {i18nc("@label UEFI variable store template", "vars"), firmware.varsPath},
                        {i18nc("@label descriptor or directory the firmware was found through", "via"), firmware.source}};
        return item;
    };
    m_firmwareList->clear();

    const QString customDir = selectedFirmwareDir();
    if (!ovmfAutoCheck->isChecked() && customDir.isEmpty()) {
        StatusList::Item directory(Status::Warning, i18n("Firmware directory"));
        directory.statusText = i18nc("@info:status", "Not chosen");
        directory.hint = i18n("KEMU searches automatically until you choose one.");
        m_firmwareList->addItem(directory);
    } else if (!customDir.isEmpty() && !Ovmf::fromFileNames({customDir}, false).isValid() && !Ovmf::fromFileNames({customDir}, true).isValid()) {
        StatusList::Item directory(Status::Warning, i18n("Firmware directory"));
        directory.statusText = i18nc("@info:status", "Not usable");
        directory.hint = i18n("It holds no firmware KEMU can use, so KEMU keeps looking in the usual places.");
        directory.details = {{{}, customDir}};
        m_firmwareList->addItem(directory);
    }

    StatusList::Item uefi(Status::Ok, i18n("UEFI firmware"));
    const Utils::OvmfPaths plain = Utils::findOvmfPaths(false, customDir);
    if (!plain.isValid()) {
        uefi.status = Status::Missing;
        uefi.hint = i18n("Install your distribution's OVMF package, for example ovmf or edk2-ovmf, or choose its directory above.");
        m_firmwareList->addItem(uefi);
        return;
    }
    uefi.description = i18n("VMs set to UEFI boot with this firmware.");
    m_firmwareList->addItem(withPaths(uefi, plain));

    // Secure Boot falls back to the plain firmware.
    StatusList::Item secureBoot(Status::Ok, i18n("Secure Boot"));
    const Utils::OvmfPaths secure = Utils::findOvmfPaths(true, customDir);
    if (!secure.secureBoot) {
        secureBoot.status = Status::Missing;
        secureBoot.hint = i18n("VMs with Secure Boot start with the firmware above, without Secure Boot.");
        m_firmwareList->addItem(secureBoot);
        return;
    }
    // Without keys the firmware stays in setup mode. Guests boot, Windows 11
    // included, but nothing is verified.
    secureBoot.description = secure.keysEnrolled
        ? i18n("With the Microsoft keys, as Windows expects.")
        : i18n("Without Microsoft keys, so Secure Boot stays in setup mode: it is not enforced, and Windows reports it as off.");
    m_firmwareList->addItem(withPaths(secureBoot, secure));
}

QWidget *SettingsDialog::createExecutablesTab()
{
    const bool editablePaths = SandboxCapabilities::instance().has(SandboxCapabilities::ExternalToolPaths);

    auto *page = new QWidget;
    auto *scrollArea = new QScrollArea;
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);

    auto *layout = new QVBoxLayout(page);
    layout->setSpacing(4);

    auto *refreshLayout = new QHBoxLayout;
    auto *refreshBtn = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18n("Re-detect All"));
    refreshBtn->setEnabled(editablePaths);
    connect(refreshBtn, &QPushButton::clicked, this, [this]() {
        ExternalTools::instance().refresh();
        QemuCapabilities::instance().refresh();
        for (int i = 0; i < m_toolWidgets.size(); ++i) {
            const QString detected = ExternalTools::instance().detectedPath(m_toolWidgets[i].tool);
            m_toolWidgets[i].pathEdit->setPlaceholderText(detected.isEmpty() ? i18n("Not found - enter a path manually") : detected);
            updateToolVersion(i);
        }
    });
    refreshLayout->addWidget(refreshBtn);
    refreshLayout->addStretch();
    layout->addLayout(refreshLayout);

    const auto &tools = ExternalTools::instance();

    for (const ExternalTools::Tool tool : ExternalTools::allTools()) {
        const QString binary = tools.defaultBinary(tool);
        const QString description = ExternalTools::displayName(tool);
        const bool unused = ExternalTools::instance().unusedTools().contains(tool);

        auto *headerLayout = new QHBoxLayout;
        headerLayout->setContentsMargins(0, 8, 0, 0);
        auto *binaryLabel = new QLabel(u"<b>%1</b>"_s.arg(binary));
        binaryLabel->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        headerLayout->addWidget(binaryLabel);
        const QString midColor = palette().color(QPalette::Mid).name();
        auto *descLabel = new QLabel(u"<font color='%1'> (%2)</font>"_s.arg(midColor, description));
        headerLayout->addWidget(descLabel);
        headerLayout->addStretch();
        layout->addLayout(headerLayout);

        auto *pathRow = new QHBoxLayout;
        auto *pathEdit = new QLineEdit;
        const QString detected = tools.detectedPath(tool);
        pathEdit->setText(tools.configuredPath(tool));
        pathEdit->setPlaceholderText(detected.isEmpty() ? i18n("Not found - enter a path manually") : detected);
        pathRow->addWidget(pathEdit);
        auto *browseBtn = new QPushButton(QIcon::fromTheme(u"document-open"_s), {});
        pathRow->addWidget(browseBtn);
        layout->addLayout(pathRow);

        auto *statusLabel = new QLabel;
        layout->addWidget(statusLabel);

        pathEdit->setReadOnly(!editablePaths);
        browseBtn->setEnabled(editablePaths);
        if (unused)
            descLabel->setText(u"<font color='%1'> (%2 - %3)</font>"_s.arg(midColor, description, i18n("not used by this build")));

        ToolWidgets tw;
        tw.tool = tool;
        tw.pathEdit = pathEdit;
        tw.statusLabel = statusLabel;
        m_toolWidgets.append(tw);

        const int idx = m_toolWidgets.size() - 1;

        connect(browseBtn, &QPushButton::clicked, this, [this, idx]() {
            const auto &tw = m_toolWidgets[idx];
            const QString file = QFileDialog::getOpenFileName(this, i18n("Select Executable"), tw.pathEdit->text());
            if (!file.isEmpty())
                tw.pathEdit->setText(file);
        });

        connect(pathEdit, &QLineEdit::textChanged, this, [this, idx]() {
            updateToolVersion(idx);
        });
    }

    // Suppressed-warnings section
    auto *suppressedBox = new QGroupBox(i18n("Suppressed Startup Warnings"));
    auto *suppressedLayout = new QVBoxLayout(suppressedBox);

    auto *suppressedLabel = new QLabel;
    suppressedLabel->setWordWrap(true);
    suppressedLayout->addWidget(suppressedLabel);

    auto *resetBtn = new QPushButton(QIcon::fromTheme(u"edit-undo"_s), i18n("Reset All Suppressed Warnings"));
    auto *btnRow = new QHBoxLayout;
    btnRow->addWidget(resetBtn);
    btnRow->addStretch();
    suppressedLayout->addLayout(btnRow);

    auto refresh = [suppressedLabel, resetBtn]() {
        const auto ids = ExternalTools::suppressedFeatureGroups();
        if (ids.isEmpty()) {
            suppressedLabel->setText(i18n("No warnings are currently suppressed."));
            resetBtn->setEnabled(false);
        } else {
            QStringList names;
            for (const auto &g : ExternalTools::featureGroups()) {
                if (ids.contains(g.id))
                    names << g.name;
            }
            suppressedLabel->setText(i18n("Currently suppressed: %1", names.join(u", "_s)));
            resetBtn->setEnabled(true);
        }
    };
    refresh();

    connect(resetBtn, &QPushButton::clicked, this, [refresh]() {
        ExternalTools::resetAllSuppressions();
        refresh();
    });

    layout->addWidget(suppressedBox);

    layout->addStretch();
    scrollArea->setWidget(page);

    auto *wrapperWidget = new QWidget;
    auto *wrapperLayout = new QVBoxLayout(wrapperWidget);
    wrapperLayout->setContentsMargins(0, 0, 0, 0);
    wrapperLayout->addWidget(scrollArea);

    for (int i = 0; i < m_toolWidgets.size(); ++i)
        updateToolVersion(i);
    return wrapperWidget;
}

QWidget *SettingsDialog::createSandboxTab()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    seccompSandboxCheck = new QCheckBox(i18n("Confine QEMU with its seccomp sandbox"));
    seccompSandboxCheck->setChecked(qemuSeccompSandbox());

    // A -sandbox on a QEMU built without seccomp is fatal, so do not offer it.
    if (!QemuCapabilities::instance().hasSeccompSandbox()) {
        seccompSandboxCheck->setEnabled(false);
        seccompSandboxCheck->setChecked(false);
        seccompSandboxCheck->setToolTip(QemuCapabilities::instance().probeSucceeded()
                                            ? i18n("The QEMU binary in use was built without seccomp support.")
                                            : i18n("KEMU could not probe the QEMU binary in use for seccomp support."));
    }
    // Off by default: what it costs in diagnosis is the larger part.
    layout->addLayout(ContextualHelp::beside(seccompSandboxCheck,
                                             i18n("<p>QEMU starts with <tt>-sandbox on,obsolete=deny,elevateprivileges=deny,"
                                                  "spawn=deny,resourcecontrol=deny</tt>. A guest that broke out of QEMU could "
                                                  "then neither start programs nor change its privileges.</p>"
                                                  "<p>A feature that needs one of these calls ends QEMU with SIGSYS, without "
                                                  "a message, which makes problems harder to find. VMs whose extra arguments "
                                                  "have their own <tt>-sandbox</tt> keep it. VMs with Vulkan run without it, "
                                                  "because Vulkan needs a helper program on the host.</p>")));

    layout->addStretch();
    return page;
}

void SettingsDialog::setupSystemPage()
{
    // Technical settings most never touch, last and in one place.
    m_systemTabs = new QTabWidget;
    m_systemTabs->setDocumentMode(true);
    m_systemTabs->addTab(createFirmwareTab(), i18n("UEFI Firmware"));
    m_systemTabs->addTab(createExecutablesTab(), i18n("Executables"));
    m_systemTabs->addTab(createSandboxTab(), i18n("QEMU Sandbox"));
    m_systemTabs->addTab(createCapabilitiesTab(), i18n("Capabilities"));

    auto *item = addPage(m_systemTabs, i18n("System"));
    item->setIcon(QIcon::fromTheme(u"preferences-system"_s));
    m_pages[Firmware] = item;
    m_pages[Executables] = item;
    m_pages[QemuSandbox] = item;
    m_pages[Capabilities] = item;
}

QWidget *SettingsDialog::createCapabilitiesTab()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    auto *headerRow = new QHBoxLayout;
    auto *intro =
        new QLabel(i18n("Shows which of KEMU's features the QEMU in use provides. "
                        "The VM settings gray out what is missing."));
    intro->setWordWrap(true);
    headerRow->addWidget(intro, 1);
    auto *checkButton = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18n("Check Again"));
    checkButton->setToolTip(i18n("Look for the programs and ask QEMU again, for example after installing a package."));
    connect(checkButton, &QPushButton::clicked, this, [this] {
        ExternalTools::instance().refresh();
        QemuCapabilities::instance().refresh();
        refreshCapabilities();
    });
    headerRow->addWidget(checkButton, 0, Qt::AlignTop);
    layout->addLayout(headerRow);

    m_capabilityWarning = InlineMessage::create(KMessageWidget::Warning);
    m_capabilityWarning->setText(i18n("KEMU could not determine what this QEMU provides, so it offers every feature."));
    layout->addWidget(m_capabilityWarning);

    m_capabilityList = new StatusList;
    m_capabilityList->setSummaryVisible(true);
    layout->addWidget(m_capabilityList, 1);

    refreshCapabilities();
    return page;
}

void SettingsDialog::refreshCapabilities()
{
    using Status = StatusList::Status;
    m_capabilityList->clear();

    // QEMU itself first: everything else depends on it.
    const QString qemuPath = ExternalTools::instance().path(ExternalTools::QemuSystem);
    StatusList::Item qemu(Status::Ok, i18n("QEMU"));
    if (qemuPath.isEmpty()) {
        qemu.status = Status::Missing;
        qemu.hint = i18n("No QEMU was found. Set its path on the Executables tab.");
    } else {
        const QString version = ExternalTools::probeVersionString(ExternalTools::QemuSystem, qemuPath);
        qemu.description = i18n("Runs the virtual machines.");
        qemu.details = {{i18nc("@label file path", "path"), qemuPath}, {i18nc("@label", "version"), version.isEmpty() ? i18n("unknown") : version}};
    }
    m_capabilityList->addSection(i18n("Emulator"));
    m_capabilityList->addItem(qemu);

    m_capabilityWarning->setVisible(!qemuPath.isEmpty() && !QemuCapabilities::instance().probeSucceeded());
    listCapabilities();
}

void SettingsDialog::listCapabilities()
{
    using Status = StatusList::Status;
    struct Capability {
        QString name;
        QString option;
        QString purpose;
        Status state;
        QString missing;
    };
    struct Section {
        QString title;
        QList<Capability> items;
    };

    const auto &qemu = QemuCapabilities::instance();
    const auto &tools = ExternalTools::instance();
    // Without a listing, QEMU's answers are guesses.
    const auto fromQemu = [known = qemu.probeSucceeded()](bool has) {
        return !known ? Status::Unknown : has ? Status::Ok : Status::Missing;
    };
    const auto toolMissing = [](ExternalTools::Tool tool) {
        return i18n("%1 was not found. Install it, or set its path on the Executables tab.", ExternalTools::displayName(tool));
    };
    // Host blobs also depend on the host kernel, which needs no probe.
    const bool blobKernel = QemuCapabilities::hostKernelSupportsGpuBlobs();
    const QString blobMissing = !qemu.hasVirtioGpuBlob()
        ? i18n("This QEMU cannot combine host blobs with 3D acceleration. That takes QEMU 9.2 or later, built with virglrenderer 1.0 or later.")
        : i18n("The host runs Linux %1. QEMU needs Linux 6.13 or later to map GPU memory into a VM.", QSysInfo::kernelVersion());
    // Venus builds on host blobs and runs in virglrenderer's render server.
    const bool blobs = qemu.hasVirtioGpuBlob() && blobKernel;
    const bool renderServer = !qemu.virglRenderServer().isEmpty();
    const QString renderServerOverride = qEnvironmentVariable(QemuCapabilities::RenderServerEnvironment);
    const QString venusMissing = !blobs ? i18n("Requires direct GPU memory access, which is not available here.")
        : !renderServerOverride.isEmpty()
        ? i18n("%1 points to %2, which is not a program.", QString::fromLatin1(QemuCapabilities::RenderServerEnvironment), renderServerOverride)
        : i18n(
              "virglrenderer's render server (virgl_render_server) was not found. It comes with virglrenderer built with Venus; "
              "Debian and Ubuntu ship it in the virgl-server package.");
    const QString nativeContextMissing = !blobs ? i18n("Requires direct GPU memory access, which is not available here.")
                                                : i18n("This QEMU cannot run DRM native contexts. That takes QEMU 11.0 or later.");
    // KEMU asks for it with Vulkan; AMD CPUs need no such request.
    const QString guestPatMissing = !qemu.hasKvmHonorGuestPat()
        ? i18n("This QEMU cannot pass the guest's memory types to KVM. That takes QEMU 11.0 or later.")
        : i18n("The host runs Linux %1. KVM honors the guest's memory types from Linux 6.16 on.", QSysInfo::kernelVersion());

    QList<Section> sections = {
        {i18n("Display"),
         {{i18n("Integrated viewer"),
           u"-display dbus"_s,
           i18n("Shows VMs in KEMU's own window, with sound and a shared clipboard."),
           fromQemu(qemu.hasDisplay(u"dbus"_s)),
           i18n("This QEMU was built without the D-Bus display.")},
          {i18n("SDL window"),
           u"-display sdl"_s,
           i18n("The window of the exported qemu.sh script, which runs without KEMU's viewer."),
           fromQemu(qemu.hasDisplay(u"sdl"_s)),
           i18n("This QEMU was built without SDL.")}}},
        {i18n("Graphics"),
         {{i18n("VirtIO graphics"),
           u"-device virtio-vga"_s,
           i18n("The recommended graphics adapter for current Linux guests."),
           fromQemu(qemu.hasDevice(u"virtio-vga"_s)),
           i18n("This QEMU lacks the virtio-vga device.")},
          {i18n("3D acceleration"),
           u"-device virtio-vga-gl"_s,
           i18n("OpenGL for Linux guests with VirtIO graphics."),
           fromQemu(qemu.hasDevice(u"virtio-vga-gl"_s)),
           i18n("This QEMU lacks the virtio-vga-gl device. Some distributions ship it in a package of its own, "
                "for example qemu-system-modules-opengl on Debian and Ubuntu.")},
          {i18n("Direct GPU memory access"),
           u"-device virtio-vga-gl,blob=on,hostmem=…"_s,
           i18n("Host blobs: with 3D acceleration, Linux guests map GPU memory directly, for OpenGL 4.6."),
           fromQemu(blobs),
           blobMissing},
          {i18n("Vulkan (Venus)"),
           u"-device virtio-vga-gl,blob=on,hostmem=…,venus=on"_s,
           i18n("Vulkan for Linux guests with 3D acceleration."),
           fromQemu(blobs && renderServer),
           venusMissing},
          {i18n("Native context"),
           u"-device virtio-vga-gl,blob=on,hostmem=…,drm_native_context=on"_s,
           i18n("Linux guests use the Mesa driver of an Intel, AMD or Qualcomm host GPU. Whether virglrenderer supports the GPU "
                "only shows in the guest."),
           fromQemu(blobs && qemu.hasVirtioGpuNativeContext()),
           nativeContextMissing},
          {i18n("Guest memory types"),
           u"-accel kvm,honor-guest-pat=auto"_s,
           i18n("On Intel CPUs, Vulkan and native contexts need it with Meteor Lake or xe graphics and with dedicated GPUs; "
                "otherwise they can hang."),
           fromQemu(qemu.hasKvmHonorGuestPat() && QemuCapabilities::hostKernelHonorsGuestPat()),
           guestPatMissing},
          {i18n("Graphics for older guests"),
           u"-device cirrus-vga, isa-cirrus-vga, isa-vga"_s,
           i18n("Cirrus Logic and ISA VGA, for guests such as DOS or early Windows."),
           fromQemu(qemu.hasDevice(u"cirrus-vga"_s) && qemu.hasDevice(u"isa-cirrus-vga"_s) && qemu.hasDevice(u"isa-vga"_s)),
           i18n("This QEMU lacks some of the cirrus-vga, isa-cirrus-vga and isa-vga devices.")}}},
        {i18n("Guest Integration"),
         {{i18n("Guest agent channels"),
           u"-device virtio-serial-pci"_s,
           i18n("Carries kemu-agent (shared clipboard, monitor arrangement) and the QEMU guest agent."),
           fromQemu(qemu.hasDevice(u"virtio-serial-pci"_s)),
           i18n("This QEMU lacks the virtio-serial-pci device.")}}},
        {i18n("Audio"),
         {{i18n("Sound in the integrated viewer"),
           u"-audiodev dbus"_s,
           i18n("Plays and records the sound of VMs shown in KEMU's own window."),
           fromQemu(qemu.hasAudiodev(u"dbus"_s)),
           i18n("This QEMU was built without the D-Bus audio backend.")},
          {i18n("PipeWire"),
           u"-audiodev pipewire"_s,
           i18n("Plays the sound of the exported qemu.sh script."),
           fromQemu(qemu.hasAudiodev(u"pipewire"_s)),
           i18n("This QEMU was built without the PipeWire audio backend.")}}},
        {i18n("Security"),
         {{i18n("seccomp sandbox"),
           u"-sandbox on"_s,
           i18n("Confines QEMU, see the QEMU Sandbox tab."),
           fromQemu(qemu.hasSeccompSandbox()),
           i18n("This QEMU was built without seccomp support.")}}},
    };

    const QString firmwareDir = selectedFirmwareDir();
    const Utils::OvmfPaths uefi = Utils::findOvmfPaths(false, firmwareDir);
    const Utils::OvmfPaths secure = Utils::findOvmfPaths(true, firmwareDir);
    sections.append({i18n("Firmware"),
                     {{i18n("UEFI"),
                       uefi.codePath,
                       i18n("Lets VMs boot with UEFI instead of a BIOS."),
                       uefi.isValid() ? Status::Ok : Status::Missing,
                       i18n("No UEFI firmware was found. Install your distribution's OVMF package, for example ovmf or edk2-ovmf, "
                            "or set its directory on the UEFI Firmware tab.")},
                      {i18n("Secure Boot"),
                       secure.secureBoot ? secure.codePath : QString(),
                       secure.keysEnrolled ? i18n("UEFI with Secure Boot and the Microsoft keys.")
                                           : i18n("UEFI with Secure Boot. Without Microsoft keys it stays in setup mode and is not enforced."),
                       secure.secureBoot ? Status::Ok : Status::Missing,
                       i18n("No Secure Boot firmware was found. It usually comes with the OVMF package.")}}});

    // Tools this build does not use are no feature that could be missing.
    Section toolSection{i18n("Programs"), {}};
    const QList<std::pair<ExternalTools::Tool, QString>> toolFeatures = {
        {ExternalTools::QemuImg, i18n("Creates, converts and snapshots disk images.")},
        {ExternalTools::Swtpm, i18n("Emulates a TPM, which Windows 11 requires.")},
        {ExternalTools::Virtiofsd, i18n("Shares folders with Windows guests.")},
    };
    for (const auto &[tool, purpose] : toolFeatures) {
        if (!tools.unusedTools().contains(tool))
            toolSection.items.append(
                {ExternalTools::displayName(tool), tools.path(tool), purpose, tools.isAvailable(tool) ? Status::Ok : Status::Missing, toolMissing(tool)});
    }
    if (!toolSection.items.isEmpty())
        sections.append(toolSection);

    for (const Section &section : std::as_const(sections)) {
        m_capabilityList->addSection(section.title);
        for (const Capability &capability : section.items) {
            StatusList::Item item(capability.state, capability.name);
            item.description = capability.purpose;
            if (capability.state == Status::Missing)
                item.hint = capability.missing;
            if (!capability.option.isEmpty())
                item.details = {{{}, capability.option}};
            m_capabilityList->addItem(item);
        }
    }
}

void SettingsDialog::setupDisplayPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    // --- Virtual machines ---
    auto *defaultsGroup = new QGroupBox(i18n("Virtual Machines"));
    auto *defaultsLayout = new QFormLayout(defaultsGroup);

    resolutionCombo = new QComboBox;
    resolutionCombo->addItem(u"1280 × 800"_s, QSize(1280, 800));
    resolutionCombo->addItem(u"1280 × 720 (HD)"_s, QSize(1280, 720));
    resolutionCombo->addItem(u"1366 × 768"_s, QSize(1366, 768));
    resolutionCombo->addItem(u"1440 × 900"_s, QSize(1440, 900));
    resolutionCombo->addItem(u"1600 × 900"_s, QSize(1600, 900));
    resolutionCombo->addItem(u"1920 × 1080 (Full HD)"_s, QSize(1920, 1080));
    resolutionCombo->addItem(u"2560 × 1440 (QHD)"_s, QSize(2560, 1440));
    resolutionCombo->addItem(u"3840 × 2160 (4K)"_s, QSize(3840, 2160));

    const QSize currentRes = getDefaultResolution();
    for (int i = 0; i < resolutionCombo->count(); ++i) {
        if (resolutionCombo->itemData(i).toSize() == currentRes) {
            resolutionCombo->setCurrentIndex(i);
            break;
        }
    }
    // Fall back to the first entry when the stored size is not offered
    if (resolutionCombo->currentIndex() < 0)
        resolutionCombo->setCurrentIndex(0);

    resolutionCombo->setToolTip(
        i18n("The resolution every VM starts with. Once the guest's graphics driver runs, the viewer window "
             "sets the resolution."));
    defaultsLayout->addRow(i18n("Initial resolution:"), resolutionCombo);
    layout->addWidget(defaultsGroup);

    // --- Screen locking ---
    auto *lockGroup = new QGroupBox(i18n("Screen Locking"));
    auto *lockLayout = new QVBoxLayout(lockGroup);

    auto *lockHint = new QLabel(i18n("Keep the screen from locking or blanking while you are working in a guest."));
    lockHint->setWordWrap(true);
    lockLayout->addWidget(lockHint);

    ssAlwaysCheck = new QCheckBox(i18n("Whenever a viewer window is open"));
    ssAlwaysCheck->setToolTip(i18n("Includes windowed viewers you are not currently interacting with."));
    ssAlwaysCheck->setChecked(inhibitScreensaverAlways());
    lockLayout->addWidget(ssAlwaysCheck);

    ssFullscreenCheck = new QCheckBox(i18n("While a viewer is fullscreen"));
    ssFullscreenCheck->setChecked(inhibitScreensaverFullscreen());
    lockLayout->addWidget(ssFullscreenCheck);

    ssGrabCheck = new QCheckBox(i18n("While the pointer is captured by a guest"));
    ssGrabCheck->setChecked(inhibitScreensaverPointerGrab());
    lockLayout->addWidget(ssGrabCheck);

    // "Always" subsumes the other two.
    auto syncLockChecks = [this](bool always) {
        ssFullscreenCheck->setEnabled(!always);
        ssGrabCheck->setEnabled(!always);
    };
    connect(ssAlwaysCheck, &QCheckBox::toggled, this, syncLockChecks);
    syncLockChecks(ssAlwaysCheck->isChecked());

    layout->addWidget(lockGroup);
    layout->addStretch();

    auto *item = addPage(page, i18n("Display"));
    item->setIcon(QIcon::fromTheme(u"preferences-desktop-display"_s));
    m_pages[Display] = item;
}

void SettingsDialog::setupAutomatedDeployPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    // --- Behaviour ---
    auto *behaviourGroup = new QGroupBox(i18n("Behavior"));
    auto *behaviourLayout = new QFormLayout(behaviourGroup);

    auto *archInfoLabel = new QLabel(i18n("Detected host architecture: <b>%1</b>", QSysInfo::currentCpuArchitecture()));
    behaviourLayout->addRow(archInfoLabel);

    allArchCheck = new QCheckBox(i18n("Show all CPU architectures in edition list"));
    allArchCheck->setChecked(showAllArchitectures());
    behaviourLayout->addRow(ContextualHelp::beside(allArchCheck,
                                                   i18n("By default only editions matching your host architecture are shown. "
                                                        "Enable this to see all architectures (note: non-native architectures "
                                                        "use slow TCG emulation instead of KVM).")));

    layout->addWidget(behaviourGroup);

    // --- Guest Defaults ---
    auto *guestGroup = new QGroupBox(i18n("Guest Defaults"));
    auto *guestLayout = new QFormLayout(guestGroup);

    const CloudDeployConfig defaults = deploymentDefaults();

    deployUserEdit = new QLineEdit(defaults.username);
    deployUserEdit->setToolTip(i18n("Login name created inside new guests."));
    guestLayout->addRow(i18n("User name:"), deployUserEdit);

    deploySshKeysEdit = new QPlainTextEdit();
    deploySshKeysEdit->setPlaceholderText(i18n("One key per line (ssh-ed25519 AAAA…)"));
    deploySshKeysEdit->setMaximumHeight(80);
    deploySshKeysEdit->setPlainText(defaults.sshKeys.join(u"\n"_s));
    guestLayout->addRow(i18n("SSH keys:"), deploySshKeysEdit);

    deployPasswordLoginCheck = new QCheckBox(i18n("Allow password login over SSH"));
    deployPasswordLoginCheck->setToolTip(i18n("The guest password itself is set per virtual machine, not here."));
    deployPasswordLoginCheck->setChecked(defaults.passwordLogin);
    guestLayout->addRow({}, deployPasswordLoginCheck);

    deployTimezoneCombo = new QComboBox();
    deployTimezoneCombo->setEditable(true);
    for (const QByteArray &tzId : QTimeZone::availableTimeZoneIds())
        deployTimezoneCombo->addItem(QString::fromUtf8(tzId));
    deployTimezoneCombo->setCurrentText(defaults.timezone);
    guestLayout->addRow(i18n("Time zone:"), deployTimezoneCombo);

    deployLocaleCombo = new QComboBox();
    deployLocaleCombo->setEditable(true);
    deployLocaleCombo->completer()->setFilterMode(Qt::MatchContains);
    for (const auto &loc : availableLocales())
        deployLocaleCombo->addItem(loc.displayName, loc.code);
    if (const int idx = deployLocaleCombo->findData(defaults.locale); idx >= 0)
        deployLocaleCombo->setCurrentIndex(idx);
    else
        deployLocaleCombo->setCurrentText(defaults.locale);
    guestLayout->addRow(i18n("Language (locale):"), deployLocaleCombo);

    deployKbCombo = new QComboBox();
    const auto keyboards = availableKeyboards();
    for (int i = 0; i < keyboards.size(); ++i) {
        QString label = keyboards[i].displayName;
        if (!keyboards[i].variant.isEmpty())
            label += u" -- %1"_s.arg(keyboards[i].variant);
        deployKbCombo->addItem(label, i);
        if (keyboards[i].layout == defaults.kbLayout && keyboards[i].variant == defaults.kbVariant)
            deployKbCombo->setCurrentIndex(deployKbCombo->count() - 1);
    }
    guestLayout->addRow(i18n("Keyboard layout:"), deployKbCombo);

    deployInstallDesktopCheck = new QCheckBox(i18n("Install the default desktop environment (if available)"));
    deployInstallDesktopCheck->setToolTip(i18n("Each cloud-init template resolves this to the packages its distribution uses."));
    deployInstallDesktopCheck->setChecked(defaults.installDesktop);
    guestLayout->addRow({}, deployInstallDesktopCheck);

    layout->addWidget(guestGroup);

    layout->addStretch();

    auto *item = addPage(page, i18n("Deployment"));
    item->setIcon(QIcon::fromTheme(u"system-run"_s));
    m_pages[AutomatedDeploy] = item;
}

void SettingsDialog::setupVirtualNetworksPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);

    networkTable = new QTableWidget(0, 6);
    networkTable->setHorizontalHeaderLabels({i18n("Name"), i18n("Gateway"), i18n("DHCP"), i18n("DNS"), i18n("NAT"), i18n("Status")});
    networkTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    networkTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    networkTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    networkTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    networkTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    networkTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
    networkTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    networkTable->setSelectionMode(QAbstractItemView::SingleSelection);
    networkTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    networkTable->verticalHeader()->setVisible(false);
    layout->addWidget(networkTable);

    auto *buttonLayout = new QHBoxLayout();
    netAddButton = new QPushButton(QIcon::fromTheme(u"list-add"_s), i18n("Add…"));
    netEditButton = new QPushButton(QIcon::fromTheme(u"document-edit"_s), i18n("Edit…"));
    netRemoveButton = new QPushButton(QIcon::fromTheme(u"list-remove"_s), i18n("Remove"));
    netEditButton->setEnabled(false);
    netRemoveButton->setEnabled(false);
    buttonLayout->addWidget(netAddButton);
    buttonLayout->addWidget(netEditButton);
    buttonLayout->addWidget(netRemoveButton);
    buttonLayout->addStretch();
    layout->addLayout(buttonLayout);

    connect(netAddButton, &QPushButton::clicked, this, &SettingsDialog::addNetwork);
    connect(netEditButton, &QPushButton::clicked, this, &SettingsDialog::editNetwork);
    connect(netRemoveButton, &QPushButton::clicked, this, &SettingsDialog::removeNetwork);
    connect(networkTable, &QTableWidget::itemSelectionChanged, this, &SettingsDialog::onNetworkSelectionChanged);
    connect(networkTable, &QTableWidget::cellDoubleClicked, this, &SettingsDialog::editNetwork);

    auto *item = addPage(page, i18n("Virtual Networks"));
    item->setIcon(QIcon::fromTheme(u"network-workgroup"_s));
    m_pages[VirtualNetworks] = item;
}

void SettingsDialog::setupTemplatesPage()
{
    m_templatesPage = new TemplatesSettingsPage;
    CloudDeployConfig preview = deploymentDefaults();
    preview.hostname = u"preview-vm"_s;
    m_templatesPage->setPreviewConfig(preview);
    auto *item = addPage(m_templatesPage, i18n("Templates"));
    item->setIcon(QIcon::fromTheme(u"document-new-from-template"_s));
    m_pages[Templates] = item;
}

void SettingsDialog::setImageDatabase(ImageDatabase *db)
{
    m_templatesPage->setImageDatabase(db);
}

void SettingsDialog::browseVmDir()
{
    const QString dir = QFileDialog::getExistingDirectory(this, i18n("Select VM storage location"), pathEdit->text());
    if (!dir.isEmpty())
        pathEdit->setText(dir);
}

void SettingsDialog::browseOvmfDir()
{
    const QString dir = QFileDialog::getExistingDirectory(this, i18n("Select OVMF firmware directory"), ovmfEdit->text());
    if (!dir.isEmpty())
        ovmfEdit->setText(dir);
}

void SettingsDialog::accept()
{
    if (saveSettings())
        KPageDialog::accept();
}

bool SettingsDialog::saveSettings()
{
    const QString vmBasePath = VmStorePaths::storePathFromInput(pathEdit->text(), QDir::homePath());
    QString pathProblem;
    switch (VmStorePaths::checkStorePath(vmBasePath)) {
    case VmStorePaths::StorePathProblem::None:
        break;
    case VmStorePaths::StorePathProblem::Relative:
        pathProblem = i18n("Enter the storage location for virtual machines as a full path, starting with / or ~.");
        break;
    case VmStorePaths::StorePathProblem::Root:
        pathProblem = i18n("The root folder cannot be the storage location for virtual machines. Choose a folder below it.");
        break;
    case VmStorePaths::StorePathProblem::NotAFolder:
        pathProblem = i18n("%1 is a file, not a folder.", vmBasePath);
        break;
    }
    if (!pathProblem.isEmpty()) {
        setCurrentPage(m_pages.value(General));
        pathEdit->setFocus();
        KMessageBox::error(this, pathProblem);
        return false;
    }

    KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    KConfigGroup general = config->group(u"General"_s);
    // The default is not stored, so it follows XDG_DATA_HOME. An empty
    // field means the default, too.
    if (vmBasePath.isEmpty() || vmBasePath == defaultVmBasePath())
        general.deleteEntry("VmBasePath");
    else
        general.writeEntry("VmBasePath", vmBasePath);
    general.writeEntry("OvmfPath", ovmfEdit->text());
    general.writeEntry("OvmfSearchAutomatically", ovmfAutoCheck->isChecked());
    // Never persist sandbox paths as user overrides; an empty entry means
    // auto-detection stays in charge.
    if (SandboxCapabilities::instance().has(SandboxCapabilities::ExternalToolPaths)) {
        for (const auto &tw : m_toolWidgets) {
            const QString key = ExternalTools::instance().configKey(tw.tool);
            general.writeEntry(key, tw.pathEdit->text().trimmed());
        }
    }
    general.writeEntry("SystemTrayIcon", trayIconCheck->isChecked());
    general.writeEntry("StartMinimizedToTray", startMinimizedCheck->isChecked());
    general.writeEntry("PerformanceMonitorEnabled", perfMonitorCheck->isChecked());
    const QSize res = resolutionCombo->currentData().toSize();
    general.writeEntry("DisplayWidth", res.width());
    general.writeEntry("DisplayHeight", res.height());
    general.writeEntry("InhibitScreensaverAlways", ssAlwaysCheck->isChecked());
    general.writeEntry("InhibitScreensaverFullscreen", ssFullscreenCheck->isChecked());
    general.writeEntry("InhibitScreensaverPointerGrab", ssGrabCheck->isChecked());
    general.writeEntry("ShowAllArchitectures", allArchCheck->isChecked());
    general.writeEntry("CloneRegenerateMac", cloneRegenerateMacCheck->isChecked());
    general.writeEntry("ImportRegenerateMac", importRegenerateMacCheck->isChecked());
    // Only when the box was offered: a QEMU without seccomp shows it unchecked
    // and must not overwrite the choice the user made for another binary.
    if (seccompSandboxCheck->isEnabled())
        general.writeEntry("QemuSeccompSandbox", seccompSandboxCheck->isChecked());

    general.writeEntry("DeployUser", deployUserEdit->text().trimmed());
    general.writeEntry("DeploySshKeys", deploySshKeysEdit->toPlainText().trimmed());
    general.writeEntry("DeployPasswordLogin", deployPasswordLoginCheck->isChecked());
    general.writeEntry("DeployTimezone", deployTimezoneCombo->currentText());

    const QVariant localeData = deployLocaleCombo->currentData();
    general.writeEntry("DeployLocale", localeData.isValid() ? localeData.toString() : deployLocaleCombo->currentText().trimmed());

    const auto keyboards = availableKeyboards();
    if (const int kbIdx = deployKbCombo->currentData().toInt(); kbIdx >= 0 && kbIdx < keyboards.size()) {
        general.writeEntry("DeployKbLayout", keyboards[kbIdx].layout);
        general.writeEntry("DeployKbVariant", keyboards[kbIdx].variant);
    }

    general.writeEntry("DeployInstallDesktop", deployInstallDesktopCheck->isChecked());

    Utils::syncConfig(*config);

    ExternalTools::instance().refresh();
    QemuCapabilities::instance().refresh();

    return true;
}

QString SettingsDialog::getVmBasePath()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return VmStorePaths::storePath(general.readEntry("VmBasePath", QString()), QDir::homePath());
}

QString SettingsDialog::defaultVmBasePath()
{
    return VmStorePaths::defaultStorePath();
}

QString SettingsDialog::getOvmfPath()
{
    // Also while KEMU searches automatically, see Utils::configuredOvmfDir().
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    return config->group(u"General"_s).readEntry("OvmfPath", QString());
}

QString SettingsDialog::selectedFirmwareDir() const
{
    return ovmfAutoCheck && !ovmfAutoCheck->isChecked() ? ovmfEdit->text().trimmed() : QString();
}

bool SettingsDialog::isPerformanceMonitorEnabled()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("PerformanceMonitorEnabled", true);
}

QSize SettingsDialog::getDefaultResolution()
{
    return Utils::defaultDisplayResolution();
}

bool SettingsDialog::showAllArchitectures()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("ShowAllArchitectures", false);
}

bool SettingsDialog::systemTrayIconEnabled()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("SystemTrayIcon", false);
}

bool SettingsDialog::startMinimizedToTray()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("StartMinimizedToTray", false);
}

bool SettingsDialog::cloneRegenerateMac()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("CloneRegenerateMac", true);
}

bool SettingsDialog::importRegenerateMac()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("ImportRegenerateMac", false);
}

bool SettingsDialog::qemuSeccompSandbox()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("QemuSeccompSandbox", false);
}

bool SettingsDialog::inhibitScreensaverAlways()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("InhibitScreensaverAlways", false);
}

bool SettingsDialog::inhibitScreensaverFullscreen()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("InhibitScreensaverFullscreen", true);
}

bool SettingsDialog::inhibitScreensaverPointerGrab()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);
    return general.readEntry("InhibitScreensaverPointerGrab", true);
}

CloudDeployConfig SettingsDialog::deploymentDefaults()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup general = config->group(u"General"_s);

    CloudDeployConfig cfg;
    cfg.username = general.readEntry("DeployUser", KUser().loginName());
    cfg.passwordLogin = general.readEntry("DeployPasswordLogin", false);
    cfg.timezone = general.readEntry("DeployTimezone", defaultTimezone());
    cfg.locale = general.readEntry("DeployLocale", defaultLocaleCode());
    cfg.installDesktop = general.readEntry("DeployInstallDesktop", false);

    const QString keys = general.readEntry("DeploySshKeys", QString());
    cfg.sshKeys = keys.isEmpty() ? detectHostSshKeys() : keys.split(u'\n', Qt::SkipEmptyParts);

    const auto keyboards = availableKeyboards();
    const int kbIdx = defaultKeyboardIndex();
    cfg.kbLayout = general.readEntry("DeployKbLayout", kbIdx >= 0 ? keyboards[kbIdx].layout : u"us"_s);
    cfg.kbVariant = general.readEntry("DeployKbVariant", QString());

    // hostname, templateId and networkTemplateId are the caller's job.
    return cfg;
}

void SettingsDialog::setNetworkManager(VirtualNetworkManager *mgr)
{
    m_networkManager = mgr;
    refreshNetworkTable();
}

void SettingsDialog::addNetwork()
{
    if (!m_networkManager)
        return;

    NetworkDialog dialog(NetworkDialog::Mode::Add, {}, m_networkManager->networks(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const VirtualNetwork net = dialog.network();
    if (!m_networkManager->addNetwork(net)) {
        KMessageBox::error(this, i18n("A network named '%1' already exists.", net.name));
        return;
    }

    refreshNetworkTable();
}

void SettingsDialog::editNetwork()
{
    if (!m_networkManager || !networkTable || networkTable->currentRow() < 0)
        return;

    const QString name = networkTable->item(networkTable->currentRow(), 0)->text();
    if (m_networkManager->isRunning(name)) {
        KMessageBox::error(this, i18n("Network '%1' is currently in use. Stop all connected VMs first.", name));
        return;
    }

    NetworkDialog dialog(NetworkDialog::Mode::Edit, m_networkManager->network(name), m_networkManager->networks(), this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    m_networkManager->updateNetwork(dialog.network());
    refreshNetworkTable();
}

void SettingsDialog::removeNetwork()
{
    if (!m_networkManager || !networkTable || networkTable->currentRow() < 0)
        return;

    const QString name = networkTable->item(networkTable->currentRow(), 0)->text();

    if (m_networkManager->isRunning(name)) {
        KMessageBox::error(this, i18n("Network '%1' is currently in use. Stop all connected VMs first.", name));
        return;
    }

    auto result = KMessageBox::questionTwoActions(this,
                                                  i18n("Delete virtual network '%1'?", name),
                                                  i18n("Confirm Deletion"),
                                                  KGuiItem(i18n("Delete"), u"edit-delete"_s),
                                                  KStandardGuiItem::cancel());

    if (result != KMessageBox::PrimaryAction)
        return;

    m_networkManager->removeNetwork(name);
    refreshNetworkTable();
}

void SettingsDialog::onNetworkSelectionChanged()
{
    const bool hasSelection = networkTable && networkTable->currentRow() >= 0;
    if (netEditButton)
        netEditButton->setEnabled(hasSelection);
    if (netRemoveButton)
        netRemoveButton->setEnabled(hasSelection);
}

void SettingsDialog::refreshNetworkTable()
{
    if (!networkTable || !m_networkManager)
        return;

    networkTable->setRowCount(0);
    for (const auto &net : m_networkManager->networks()) {
        const int row = networkTable->rowCount();
        networkTable->insertRow(row);

        networkTable->setItem(row, 0, new QTableWidgetItem(net.name));

        const QString gwText = net.gateway.isEmpty() ? i18n("(not set)") : u"%1/%2"_s.arg(net.gateway).arg(net.prefixLength);
        networkTable->setItem(row, 1, new QTableWidgetItem(gwText));

        QString dhcpText;
        if (!net.enableDhcp)
            dhcpText = i18n("Off");
        else if (net.dhcpRangeStart.isEmpty())
            dhcpText = i18n("Auto");
        else
            dhcpText = u"%1 – %2"_s.arg(net.dhcpRangeStart, net.dhcpRangeEnd);
        networkTable->setItem(row, 2, new QTableWidgetItem(dhcpText));

        networkTable->setItem(row, 3, new QTableWidgetItem(net.enableDhcp && net.enableDns ? i18n("Yes") : i18n("No")));

        networkTable->setItem(row, 4, new QTableWidgetItem(net.enableNat ? i18n("Yes") : i18n("No")));

        QString statusText;
        if (m_networkManager->isRunning(net.name)) {
            const int count = m_networkManager->connectedVmCount(net.name);
            statusText = i18np("Running (%1 VM)", "Running (%1 VMs)", count);
        } else {
            statusText = i18n("Stopped");
        }
        networkTable->setItem(row, 5, new QTableWidgetItem(statusText));
    }
}

void SettingsDialog::updateToolVersion(int index)
{
    if (index < 0 || index >= m_toolWidgets.size())
        return;

    const auto &tw = m_toolWidgets[index];
    if (!tw.pathEdit || !tw.statusLabel)
        return;

    if (ExternalTools::instance().unusedTools().contains(tw.tool)) {
        const KColorScheme mutedScheme(QPalette::Disabled, KColorScheme::View);
        const QString col = mutedScheme.foreground(KColorScheme::NegativeText).color().name();
        tw.statusLabel->setText(i18n("<font color='%1'><i>Deactivated in sandbox mode.</i></font>", col));
        return;
    }

    const QString typed = tw.pathEdit->text().trimmed();
    const QString path = typed.isEmpty() ? ExternalTools::instance().detectedPath(tw.tool) : typed;

    const KColorScheme scheme(QPalette::Active, KColorScheme::View);

    if (path.isEmpty() || !QFileInfo::exists(path)) {
        const QString col = scheme.foreground(KColorScheme::NegativeText).color().name();
        tw.statusLabel->setText(i18n("<font color='%1'><b>Executable not found.</b></font>", col));
        return;
    }

    const QString version = ExternalTools::probeVersionString(tw.tool, path);

    if (!version.isEmpty()) {
        const QString col = scheme.foreground(KColorScheme::PositiveText).color().name();
        tw.statusLabel->setText(i18n("<font color='%1'>%2</font>", col, version));
    } else {
        const QFileInfo fi(path);
        if (fi.isExecutable()) {
            const QString col = scheme.foreground(KColorScheme::PositiveText).color().name();
            tw.statusLabel->setText(i18n("<font color='%1'>Found (no version info)</font>", col));
        } else {
            const QString col = scheme.foreground(KColorScheme::NeutralText).color().name();
            tw.statusLabel->setText(i18n("<font color='%1'><b>File exists but is not executable.</b></font>", col));
        }
    }
}

QStringList SettingsDialog::detectHostSshKeys()
{
    const QDir sshDir(QDir::homePath() + u"/.ssh"_s);
    QStringList keys;

    // Preference order matches what ssh-keygen produces by default today.
    for (const auto &name : {u"id_ed25519.pub"_s, u"id_ecdsa.pub"_s, u"id_rsa.pub"_s}) {
        QFile file(sshDir.absoluteFilePath(name));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString key = QString::fromUtf8(file.readAll()).trimmed();
        if (!key.isEmpty())
            keys.append(key);
    }

    return keys;
}
