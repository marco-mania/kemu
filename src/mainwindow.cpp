/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mainwindow.h"

#include "const.h"
#include "dbusdisplay/dbusdisplayconst.h"
#include "dbusdisplay/displayconsoles.h"
#include "dialogs/agentmediumdialog.h"
#include "dialogs/clonevmdialog.h"
#include "dialogs/deploymentabortdialog.h"
#include "dialogs/diskpassworddialog.h"
#include "dialogs/editvmdialog.h"
#include "dialogs/licenseagreementdialog.h"
#include "dialogs/missingtoolsdialog.h"
#include "dialogs/newdiskpassworddialog.h"
#include "dialogs/newvmdialog.h"
#include "dialogs/settingsdialog.h"
#include "dialogs/snapshotdialog.h"
#include "dialogs/templatessettingspage.h"
#include "jobs/clonejob.h"
#include "jobs/diskimportjob.h"
#include "jobs/diskpasswordjob.h"
#include "jobs/downloadjob.h"
#include "jobs/encryptdiskjob.h"
#include "jobs/expanddiskjob.h"
#include "jobs/exportjob.h"
#include "jobs/importjob.h"
#include "jobs/ovaexportjob.h"
#include "jobs/ovaimportjob.h"
#include "jobs/shrinkjob.h"
#include "runtime/vmruntimeinfo.h"
#include "utils/asynchelperprocess.h"
#include "utils/cloudimagedeployer.h"
#include "utils/discardoverlays.h"
#include "utils/diskencryption.h"
#include "utils/diskimagecheck.h"
#include "utils/diskkeystore.h"
#include "utils/guestagentmedium.h"
#include "utils/kemuagentclient.h"
#include "utils/keyspecs.h"
#include "utils/linkedclones.h"
#include "utils/modaldialog.h"
#include "utils/qemucapabilities.h"
#include "utils/qemucommandbuilder.h"
#include "utils/qemuimgprocess.h"
#include "utils/sandboxcapabilities.h"
#include "utils/snapshotmanager.h"
#include "utils/startupchain.h"
#include "utils/tpmstate.h"
#include "utils/usbenumerator.h"
#include "utils/utils.h"
#include "utils/vmconfig.h"
#include "utils/windowopened.h"
#include "widgets/trayicon.h"
#include "widgets/vmoverview.h"

#include "kemu_debug.h"

#include <KFormat>
#include <KIO/FileCopyJob>
#include <KNotification>
#include <KNotifyConfigWidget>
#include <KWindowSystem>

#include <QProgressDialog>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QTextDocument>
#include <QToolButton>
#include <QtSvg>

#include <KNewPasswordDialog>

extern "C" {
#include <fcntl.h>
#include <sys/prctl.h>
#include <unistd.h>
}

#include <cerrno>
#include <utility>

namespace
{
// For the ways in that bypass the action states, such as the tray or a
// click right after the start.
QString monitorNotReadyText(const QString &vmName)
{
    return i18n("QEMU does not answer for '%1' yet. If the virtual machine has just started, try again in a moment.", vmName);
}

// QEMU's answer when the guest has locked the CD tray, as Linux does while
// the disc is mounted: "Device 'cdrom0' is locked and force was not
// specified, wait for tray to open and try again". QEMU has then sent the
// guest an eject request; udev's cdrom_id answers it by unlocking and opening
// the tray, and DEVICE_TRAY_MOVED then takes the image out of the
// configuration.
bool isTrayLockedByGuest(const QString &qmpError)
{
    return qmpError.contains(u"is locked"_s);
}

// Gives a window of the VM the icon the user chose for it, without the state
// emblems of the list. Title bar and task switcher show it; Plasma's task
// manager stays with the application icon of the desktop file.
void setVmWindowIcon(QWidget *window, const VmEntry *entry)
{
    if (entry)
        window->setWindowIcon(entry->config.icon(KEMUConst::DetailViewIconSize));
}

// The guest's architecture as "uname -m" names it, as kemu-agent bundles do.
QString guestArchitectureName(VMSpecs::Architecture architecture)
{
    switch (architecture) {
    case VMSpecs::Architecture::X86_64:
        return u"x86_64"_s;
    case VMSpecs::Architecture::I386:
        return u"i686"_s;
    case VMSpecs::Architecture::Aarch64:
        return u"aarch64"_s;
    case VMSpecs::Architecture::Riscv64:
        return u"riscv64"_s;
    }
    return {};
}

// Why the kemu-agent CD image is not offered for a guest; empty when it is.
// kemu-agent runs in Linux guests; "Other" may well be one.
QString agentMediumBlocker(const VMConfig &config)
{
    switch (config.osFamily()) {
    case VMSpecs::OsFamily::Windows:
        return i18nc("@info:tooltip", "kemu-agent is not available for Windows guests yet");
    case VMSpecs::OsFamily::BSD:
        return i18nc("@info:tooltip", "kemu-agent is not available for BSD guests yet");
    case VMSpecs::OsFamily::DOS:
        return i18nc("@info:tooltip", "kemu-agent is not available for DOS guests");
    case VMSpecs::OsFamily::Linux:
    case VMSpecs::OsFamily::Other:
        break;
    }
    return {};
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : KXmlGuiWindow(parent)
{
    setupUi();
    setupActions();

    qApp->installEventFilter(this);

    jobTracker = new KUiServerV2JobTracker(this);

    setupGUI(Default, u"kemuui.rc"_s);

    m_networkManager = new VirtualNetworkManager(this);
    m_networkManager->load();

    m_runtimeManager = new VmRuntimeManager(veModel, m_networkManager, this);
    m_diskKeyStore = new DiskKeyStore(this, this);
    connect(m_runtimeManager, &VmRuntimeManager::runtimeTearingDown, this, &MainWindow::stopDbusViewer);
    connect(m_runtimeManager, &VmRuntimeManager::vmStarted, this, &MainWindow::onVmStarted);
    connect(m_runtimeManager, &VmRuntimeManager::qmpReady, this, &MainWindow::onQmpReady);
    connect(m_runtimeManager, &VmRuntimeManager::qmpEvent, this, &MainWindow::onQMPEvent);
    connect(m_runtimeManager, &VmRuntimeManager::startFailed, this, &MainWindow::onVmStartFailed);
    connect(m_runtimeManager, &VmRuntimeManager::vmExited, this, &MainWindow::onVmExited);
    connect(m_runtimeManager, &VmRuntimeManager::perfSample, this, &MainWindow::onPerfSample);
    connect(m_runtimeManager, &VmRuntimeManager::guestAgentChanged, this, [this](const QString &vmName) {
        pushGuestAgentStateToViewer(vmName);
        if (currentConfig.name() == vmName) {
            updateDetails();
            updateActionStates();
        }
    });
    connect(m_runtimeManager, &VmRuntimeManager::perfMonitoringStarted, this, &MainWindow::activatePerfMonitorFor);

    const QDir dir = getVmBaseDir();
    if (!dir.exists())
        dir.mkpath(u"."_s);

    loadVmList();

    // At startup, a .part file means a previous save was interrupted, and a
    // .discard/ that KEMU ended during a run that discards its changes: QEMU
    // dies with KEMU, so no run is left that uses it.
    for (const QString &name : veModel->vmNames()) {
        const QString vmDir = getVmDir(name).absolutePath();
        SaveStateManager::cleanupStalePart(vmDir, name);
        DiscardOverlays::remove(vmDir);
    }

    m_launcher = new VmLauncher(this);
    m_sessionGuard = new SessionGuard(this);
    connect(m_sessionGuard, &SessionGuard::aboutToSleep, this, &MainWindow::onAboutToSleep);
    connect(m_sessionGuard, &SessionGuard::wokeUp, this, &MainWindow::onWokeUp);
    // Forced shutdown: same damage control as for sleep, nothing slower fits.
    connect(m_sessionGuard, &SessionGuard::aboutToShutdown, this, &MainWindow::onAboutToSleep);
    connect(m_sessionGuard, &SessionGuard::powerOffFailed, this, [this](const QString &error) {
        KMessageBox::error(this, i18n("The host could not be shut down:\n%1", error), i18nc("@title:window", "Shutdown Failed"));
    });

    connect(veModel, &VirtualEnvironmentModel::vmStateChanged, this, [this](const QString &vmName) {
        updateSessionInhibitors();
        pushHostShutdownStateToViewer(vmName);
        if (m_trayIcon)
            m_trayIcon->refresh();

        if (!m_quitWhenDoneVm.isEmpty()) {
            const VmEntry *e = veModel->entryByName(vmName);
            const bool live = e && (e->state == VmEntry::State::Running || e->state == VmEntry::State::Deploying);
            if (vmName != m_quitWhenDoneVm && live)
                m_quitWhenDoneVm.clear(); // more than the one VM now
            else if (vmName == m_quitWhenDoneVm)
                checkQuitWhenDone();
        }
    });
    updateSessionInhibitors();
    updateTrayIcon();

    // preselect first VM
    if (veModel->rowCount() > 0) {
        QModelIndex firstIndex = veModel->index(0, 0);

        if (veModel->hasChildren(firstIndex) && veModel->data(firstIndex, VirtualEnvironmentModel::ItemTypeRole).toInt() == VirtualEnvironmentModel::Folder) {
            if (veTreeView->isExpanded(firstIndex)) {
                const QModelIndex firstChild = veModel->index(0, 0, firstIndex);
                if (firstChild.isValid())
                    firstIndex = firstChild;
            }
        }

        veTreeView->setCurrentIndex(firstIndex);
    }

    updateActionStates();

    // coming from setupUi()
    connect(veTreeView, &VirtualEnvironmentTreeView::expanded, this, [this]() {
        saveFolderStructure();
    });
    connect(veTreeView, &VirtualEnvironmentTreeView::collapsed, this, [this]() {
        saveFolderStructure();
    });

    if (!m_imageDatabase.load()) {
        // Non-fatal: VMs can still be created manually, only the OS presets
        // and automated deployment are unavailable.
        KMessageBox::information(this,
                                 i18n("The operating system template database could not be loaded.\n"
                                      "Creating virtual machines still works, but OS presets and "
                                      "automated deployment are unavailable."),
                                 i18n("Template Database Unavailable"),
                                 u"TemplateDbMissingWarning"_s);
    }

    QTimer::singleShot(0, this, [this]() {
        auto missing = ExternalTools::instance().missingFeatureGroups();

        // drop suppressible groups the user has silenced
        missing.erase(std::remove_if(missing.begin(),
                                     missing.end(),
                                     [](const ExternalTools::FeatureGroup &g) {
                                         return g.suppressible && ExternalTools::isWarningSuppressed(g.id);
                                     }),
                      missing.end());

        if (missing.isEmpty())
            return;

        MissingToolsDialog dlg(missing, this);
        dlg.exec();
        if (dlg.openSettingsRequested())
            openSettingsPage(SettingsDialog::Executables);
    });
}

MainWindow::~MainWindow()
{
    // The window is going away: nothing left to update, and onVmExited() must
    // not open dialogs while the destructor runs.
    if (m_runtimeManager)
        m_runtimeManager->disconnect(this);

    delete m_hostShutdownDialog; // parentless, see offerHostShutdown()

    for (auto job : std::as_const(creatingVMs)) {
        if (job) {
            job->disconnect();
            job->kill();
        }
    }
    creatingVMs.clear();

    for (auto job : std::as_const(activeImports)) {
        if (job) {
            job->disconnect();
            job->kill();
        }
    }
    activeImports.clear();

    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (!e)
            continue;

        // Own reference: clearRuntimeState() nulls the entry's pointer while
        // finished() is emitted from inside waitForFinished().
        const QPointer<KProcess> process = e->qemuProcess;
        if (process && process->state() == KProcess::Running) {
            process->terminate();
            if (!process->waitForFinished(2000))
                process->kill();
        }

        m_runtimeManager->tearDown(name);
    }
}

bool MainWindow::queryClose()
{
    // With a tray icon, closing the window only hides it; Quit ends KEMU.
    // The exit policy's final close() goes the usual way, and so will a logout
    // once Qt reports it under Wayland.
    if (m_trayIcon && !m_quitRequested && !m_exitPolicyDone && !qApp->isSavingSession() && TrayIcon::isAvailable()) {
        KMessageBox::information(this,
                                 i18n("KEMU keeps running in the system tray, and so do its virtual machines. "
                                      "Choose <b>Quit</b> to end KEMU."),
                                 i18nc("@title:window", "Minimized to Tray"),
                                 u"MinimizedToTrayInfo"_s);
        hide();
        return false;
    }

    bool hasShrinking = false, hasRunning = false;
    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (!e)
            continue;
        if (e->state == VmEntry::State::Shrinking || e->state == VmEntry::State::Flattening || e->state == VmEntry::State::Encrypting
            || e->state == VmEntry::State::Decrypting)
            hasShrinking = true;
        if (e->state == VmEntry::State::Running || e->state == VmEntry::State::Deploying)
            hasRunning = true;
    }
    if (hasShrinking) {
        auto result = KMessageBox::warningTwoActions(this,
                                                     i18n("Disk compaction is still in progress. "
                                                          "If you close the window, the operation(s) will be aborted "
                                                          "and the disk image(s) will remain unchanged.\n\n"
                                                          "Do you really want to proceed?"),
                                                     i18nc("@title:window", "Confirm Exit"),
                                                     KStandardGuiItem::close(),
                                                     KStandardGuiItem::cancel());

        if (result != KMessageBox::PrimaryAction)
            return false;
    }

    if (!m_cloudDeployJobs.isEmpty()) {
        const auto result = KMessageBox::warningTwoActions(this,
                                                           i18n("A cloud image is still being prepared. "
                                                                "Closing the window will wait for the running "
                                                                "qemu-img operation to finish, which can take "
                                                                "several minutes.\n\n"
                                                                "Do you really want to proceed?"),
                                                           i18nc("@title:window", "Confirm Exit"),
                                                           KStandardGuiItem::close(),
                                                           KStandardGuiItem::cancel());

        if (result != KMessageBox::PrimaryAction)
            return false;
    }

    if (hasRunning && !m_exitPolicyDone) {
        const ExitChoice choice = askExitChoice();

        if (choice == ExitChoice::Cancel)
            return false;

        if (choice == ExitChoice::ApplyPolicy) {
            statusBar()->showMessage(i18n("Shutting down virtual machines…"));
            applyExitPolicy();
            return false; // the watcher calls close() again once we are done
        }
        // QuitNow falls through: viewers are torn down and QEMU dies with us.
    }

    const QStringList viewerNames = m_runtimeManager->vmNamesWithViewer();
    for (const QString &name : viewerNames)
        stopDbusViewer(name);

    return true;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == qApp) {
        const QEvent::Type t = event->type();
        if (t == QEvent::ApplicationPaletteChange || t == QEvent::ThemeChange || t == QEvent::StyleChange) {
            qCDebug(KEMU) << "Theme/palette change detected" << t;

            QTimer::singleShot(0, this, [this]() {
                updateDetails();
            });
        }
    }
    return KXmlGuiWindow::eventFilter(watched, event);
}

QDir MainWindow::getVmBaseDir() const
{
    return QDir(SettingsDialog::getVmBasePath());
}

QDir MainWindow::getVmDir(const QString &vmName) const
{
    return getVmBaseDir().absoluteFilePath(vmName);
}

VmStorePaths::Removal MainWindow::removeVmDir(const QString &vmName)
{
    const QDir vmDir = getVmDir(vmName);
    const VmStorePaths::Removal removal = VmStorePaths::removeVmDir(getVmBaseDir(), vmDir);
    switch (removal) {
    case VmStorePaths::Removal::Removed:
        break;
    case VmStorePaths::Removal::LinkRemoved:
        qCInfo(KEMU) << "Removed the link" << vmDir.absolutePath() << "and kept what it points to";
        break;
    case VmStorePaths::Removal::Incomplete:
        qCWarning(KEMU) << "Could not remove everything in" << vmDir.absolutePath();
        break;
    case VmStorePaths::Removal::Refused:
        qCWarning(KEMU) << "Refusing to remove a directory outside the VM store:" << vmDir.absolutePath();
        break;
    }
    return removal;
}

void MainWindow::setupUi()
{
    setWindowTitle(i18n("KEMU – Virtual Machine Manager"));
    resize(1280, 800);

    auto *centralWidget = new QWidget(this);
    auto *mainLayout = new QVBoxLayout(centralWidget);
    mainLayout->setContentsMargins(0, 0, 0, 0);

    auto *splitter = new QSplitter(Qt::Horizontal, centralWidget);

    // --- LEFT ---
    auto *leftContainer = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(leftContainer);
    leftLayout->setContentsMargins(4, 4, 4, 4);

    // Header Layout: Label (left), Stretch (center), Button (right)
    auto *leftHeaderLayout = new QHBoxLayout();
    auto *titleLabel = new QLabel(i18n("<b>Virtual Machines</b>"));

    auto *addVmButton = new QToolButton();
    addVmButton->setIcon(QIcon::fromTheme(u"list-add"_s));
    addVmButton->setToolTip(i18n("Create a new Virtual Machine"));
    addVmButton->setAutoRaise(true);
    connect(addVmButton, &QToolButton::clicked, this, &MainWindow::createNewVM);

    leftHeaderLayout->addWidget(titleLabel);
    leftHeaderLayout->addStretch();
    leftHeaderLayout->addWidget(addVmButton);

    // --- VM-Tree ---
    veModel = new VirtualEnvironmentModel(&m_imageDatabase, this);

    veTreeView = new VirtualEnvironmentTreeView();
    veTreeView->setModel(veModel);
    veTreeView->setHeaderHidden(true);
    veTreeView->setRootIsDecorated(true);
    veTreeView->setIconSize(QSize(32, 32));
    veTreeView->setItemDelegate(new VirtualEnvironmentItemDelegate(veTreeView));
    veTreeView->setAlternatingRowColors(true);
    veTreeView->setMinimumWidth(220);
    veTreeView->setContextMenuPolicy(Qt::CustomContextMenu);
    veTreeView->setSelectionMode(QAbstractItemView::SingleSelection);
    veTreeView->setAnimated(true);
    veTreeView->setIndentation(16);

    // Drag & Drop
    veTreeView->setDragEnabled(true);
    veTreeView->setAcceptDrops(true);
    veTreeView->setDropIndicatorShown(true);
    veTreeView->setDragDropMode(QAbstractItemView::DragDrop);
    veTreeView->setDefaultDropAction(Qt::MoveAction);

    connect(veTreeView->selectionModel(), &QItemSelectionModel::currentChanged, this, &MainWindow::onTreeSelectionChanged);
    connect(veTreeView, &VirtualEnvironmentTreeView::doubleClicked, this, &MainWindow::onTreeDoubleClicked);
    connect(veTreeView, &VirtualEnvironmentTreeView::customContextMenuRequested, this, &MainWindow::showContextMenu);
    connect(veTreeView, &VirtualEnvironmentTreeView::itemDropped, this, &MainWindow::onDropCompleted);

    connect(veTreeView,
            &VirtualEnvironmentTreeView::mediaIconClicked,
            this,
            [this](const QString &vmName, VirtualEnvironmentItemDelegate::MediaType type, const QPoint &pos) {
                selectVmByName(vmName);

                QMenu menu(this);
                if (type == VirtualEnvironmentItemDelegate::MediaType::Cd) {
                    menu.addAction(actionCollection()->action(u"vm_change_iso"_s));
                    menu.addAction(actionCollection()->action(u"vm_eject_iso"_s));
                    menu.addSeparator();
                    menu.addAction(actionCollection()->action(u"vm_insert_agent_medium"_s));
                } else {
                    menu.addAction(actionCollection()->action(u"vm_change_floppy"_s));
                    menu.addAction(actionCollection()->action(u"vm_eject_floppy"_s));
                }
                menu.exec(pos);
            });

    leftLayout->addLayout(leftHeaderLayout);
    leftLayout->addWidget(veTreeView);

    // --- RIGHT ---
    auto *rightContainer = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(rightContainer);
    rightLayout->setContentsMargins(4, 4, 4, 4);

    // Local toolbar
    vmActionBar = new QToolBar();
    vmActionBar->setIconSize(QSize(22, 22));
    vmActionBar->setMovable(false);

    vmOverview = new VmOverview();
    connect(vmOverview, &VmOverview::linkActivated, this, [this](const QString &link) {
        const QUrl url(link);
        if (url.scheme() == "copy-pid"_L1) {
            const QString pidString = url.path();
            QGuiApplication::clipboard()->setText(pidString);
            QToolTip::showText(QCursor::pos(), i18n("PID %1 copied to clipboard", pidString), vmOverview, QRect(), 2000);
        } else if (url.scheme() == "copy-ip"_L1) {
            const QString address = url.path();
            QGuiApplication::clipboard()->setText(address);
            QToolTip::showText(QCursor::pos(), i18n("%1 copied to clipboard", address), vmOverview, QRect(), 2000);
        }
    });

    // The media cards offer what the media icons in the list do; every other
    // card, and the header, leads to its setting in the VM settings.
    connect(vmOverview, &VmOverview::cardActivated, this, [this](const QString &id, const QPoint &anchor) {
        const bool cd = id == u"cdrom"_s;
        if (cd || id == u"floppy"_s) {
            QMenu menu(this);
            menu.addAction(actionCollection()->action(cd ? u"vm_change_iso"_s : u"vm_change_floppy"_s));
            menu.addAction(actionCollection()->action(cd ? u"vm_eject_iso"_s : u"vm_eject_floppy"_s));
            if (cd) {
                menu.addSeparator();
                menu.addAction(actionCollection()->action(u"vm_insert_agent_medium"_s));
            }
            menu.exec(anchor);
            return;
        }

        using Setting = EditVmDialog::Setting;
        static const QHash<QString, Setting> settings{
            {u"general"_s, Setting::General},
            {u"cpu"_s, Setting::Cores},
            {u"memory"_s, Setting::Memory},
            {u"chipset"_s, Setting::Chipset},
            {u"boot"_s, Setting::Firmware},
            {u"display"_s, Setting::Display},
            {u"sound"_s, Setting::Sound},
            {u"usb"_s, Setting::Usb},
            {u"network"_s, Setting::Network},
            {u"port-forwarding"_s, Setting::PortForwarding},
            {u"shared-folder"_s, Setting::SharedFolder},
        };
        // Disks are "disk:" and their row in the disk list.
        if (id.startsWith(u"disk:"_s)) {
            const int row = id.mid(5).toInt();
            editVmSettings([row](EditVmDialog &dialog) {
                dialog.showSetting(Setting::Disk, row);
            });
        } else if (const auto it = settings.constFind(id); it != settings.cend()) {
            const Setting setting = it.value();
            editVmSettings([setting](EditVmDialog &dialog) {
                dialog.showSetting(setting);
            });
        }
    });
    connect(vmOverview, &VmOverview::fileDropped, this, [this](const QString &id, const QString &path) {
        if (id == u"cdrom"_s)
            changeISOForVm(currentConfig.name(), path);
        else if (id == u"floppy"_s)
            changeFloppyForVm(currentConfig.name(), path);
    });

    rightLayout->addWidget(vmActionBar);

    rightLayout->addWidget(vmOverview);

    perfMonitor = new PerformanceMonitorWidget();
    perfMonitor->setActive(false);
    perfMonitor->setVisible(SettingsDialog::isPerformanceMonitorEnabled());
    rightLayout->addWidget(perfMonitor);

    // --- FINISH ---
    mainLayout->addWidget(splitter);
    setCentralWidget(centralWidget);

    splitter->setSizes({250, 500});
    statusBar()->showMessage(i18n("Ready."));
}

bool MainWindow::startDbusViewer(const QString &vmName)
{
    // Already running? Just bring the existing window to the front.
    if (auto *rt = m_runtimeManager->runtime(vmName); rt && rt->viewer) {
        auto &existing = *rt->viewer;
        if (existing.window) {
            existing.window->raise();
            existing.window->activateWindow();
            return true;
        }
        // Stale entry without a window: drop it, otherwise the re-validation
        // below would discard the connection we are about to establish.
        stopDbusViewer(vmName);
    }

    // --- Rendezvous via QMP ---
    // The p2p display connection is handed to QEMU through QMP, so a live
    // QMP session is the precondition. Right after VM start it may not be
    // up yet; retry briefly instead of blocking.
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!m_runtimeManager->hasLiveQemu(vmName)) {
        // VM died or was stopped while we were (re)trying: abort silently.
        m_runtimeManager->runtimeFor(vmName).viewerConnectAttempts = 0;
        return false;
    }

    QMPClient *qmp = entry->qmpClient.data();
    if (!qmp || !qmp->isConnected()) {
        auto &rt = m_runtimeManager->runtimeFor(vmName);
        if (rt.viewerConnectAttempts < kViewerConnectMaxAttempts) {
            ++rt.viewerConnectAttempts;
            QTimer::singleShot(kViewerConnectRetryMs, this, [this, vmName] {
                startDbusViewer(vmName);
            });
            return true; // handshake initiated, completion is async
        }
        m_runtimeManager->runtimeFor(vmName).viewerConnectAttempts = 0;
        KMessageBox::error(this,
                           i18n("Display connection for '%1' not available (no QMP after %2 attempts).", vmName, kViewerConnectMaxAttempts),
                           i18n("Viewer Error"));
        return false;
    }
    m_runtimeManager->runtimeFor(vmName).viewerConnectAttempts = 0;

    // --- Socketpair: one end for QEMU, one end for us ---
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0) {
        KMessageBox::error(this, i18n("socketpair() failed: %1", QString::fromLocal8Bit(strerror(errno))), i18n("Viewer Error"));
        return false;
    }

    // Hand sv[0] to QEMU. Pipelined on purpose: QMP executes commands in
    // order, so add_client may reference the fd name without waiting for
    // the getfd reply. Waiting here would deadlock: our GDBus handshake
    // below cannot complete before add_client is processed.
    const QString fdname = u"dbus-display-%1"_s.arg(vmName);
    qmp->sendFileDescriptor(fdname, sv[0], [](QMPResult r) {
        if (!r.success)
            qCWarning(KEMU) << "getfd failed:" << r.errorMessage;
    });

    QJsonObject args;
    args[u"protocol"_s] = u"@dbus-display"_s;
    args[u"fdname"_s] = fdname;
    qmp->sendCommand(u"add_client"_s, args, [vmName](QMPResult r) {
        if (!r.success)
            qCWarning(KEMU) << "add_client failed for" << vmName << ":" << r.errorMessage;
    });

    // --- Our end: asynchronous GDBus handshake with timeout ---
    QemuControlConnection::createAsync(sv[1], this, kViewerHandshakeTimeoutMs, [this, vmName](QemuControlConnection *ctrl, const QString &err) {
        if (!ctrl) {
            KMessageBox::error(this,
                               i18n("Failed to establish the display connection for '%1': %2\n\n"
                                    "This requires QEMU 7.0 or newer with D-Bus display support.",
                                    vmName,
                                    err),
                               i18n("Viewer Error"));
            return;
        }

        // The handshake ran through the event loop; re-validate the world.
        if (!m_runtimeManager->hasLiveQemu(vmName) || m_runtimeManager->hasViewer(vmName)) {
            ctrl->deleteLater(); // never delete synchronously: we are inside the bridge's dispatch
            return;
        }

        finishDbusViewer(vmName, ctrl);
    });

    return true; // handshake initiated, completion is async
}

void MainWindow::registerDbusDisplayListener(QemuControlConnection *ctrl,
                                             const QString &consolePath,
                                             std::function<void(QemuDisplayListener *, const QString &)> done)
{
    auto *listener = new QemuDisplayListener(ctrl);
    listener->setObjectName(consolePath);
    const int fd = listener->createSocketPair();
    if (fd < 0) {
        delete listener;
        done(nullptr, u"Could not create the display listener socket"_s);
        return;
    }

    ctrl->callWithFd(consolePath,
                     KemuDbusDisplayConst::ConsoleIface,
                     u"RegisterListener"_s,
                     fd,
                     [listener = QPointer<QemuDisplayListener>(listener), done = std::move(done)](bool ok, const QString &error) {
                         if (!listener)
                             return;
                         if (!ok || !listener->connectListener()) {
                             listener->deleteLater();
                             done(nullptr, ok ? u"Could not connect the display listener"_s : error);
                             return;
                         }
                         done(listener, QString());
                     });
}

void MainWindow::finishDbusViewer(const QString &vmName, QemuControlConnection *ctrl)
{
    const QString consolePath = KemuDbusDisplayConst::ConsolePathPrefix + u"0"_s;

    registerDbusDisplayListener(ctrl, consolePath, [this, vmName, ctrl, consolePath](QemuDisplayListener *displayListener, const QString &err) {
        // The reply went through the event loop; re-validate the world.
        const bool vmAlive = m_runtimeManager->hasLiveQemu(vmName) && !m_runtimeManager->hasViewer(vmName);

        if (!displayListener || !vmAlive) {
            if (vmAlive && !displayListener) {
                qCWarning(KEMU) << "RegisterListener failed:" << err;
                KMessageBox::error(this, i18n("Display registration for '%1' failed: %2", vmName, err), i18n("Viewer Error"));
            }
            if (displayListener)
                displayListener->deleteLater();
            ctrl->deleteLater();
            return;
        }

        VmRuntimeInfo::ViewerState state;
        state.ctrl = ctrl;
        state.displayListener = displayListener;
        state.mouseMapping = QSharedPointer<MultiheadMouseMapping>::create(consolePath);
        const auto config = KSharedConfig::openConfig(u"kemurc"_s);
        const auto geometryGroup = config->group(u"ViewerState"_s).group(vmName);
        const int placement = geometryGroup.readEntry(u"SecondaryPlacement"_s, int(MultiheadMouseMapping::SecondaryPlacement::Automatic));
        if (placement >= 0 && placement <= int(MultiheadMouseMapping::SecondaryPlacement::Automatic))
            state.mouseMapping->setSecondaryPlacement(static_cast<MultiheadMouseMapping::SecondaryPlacement>(placement));
        state.mouseMapping->setSecondaryPosition(QPoint(geometryGroup.readEntry(u"SecondaryX"_s, 1920), geometryGroup.readEntry(u"SecondaryY"_s, 0)));
        if (geometryGroup.hasKey(u"DetectedSecondaryX"_s) && geometryGroup.hasKey(u"DetectedSecondaryY"_s))
            state.mouseMapping->setDetectedPosition(
                QPoint(geometryGroup.readEntry(u"DetectedSecondaryX"_s, 0), geometryGroup.readEntry(u"DetectedSecondaryY"_s, 0)));
        connect(state.mouseMapping.get(), &MultiheadMouseMapping::secondaryPositionDetected, this, [vmName](const QPoint &position) {
            qCDebug(KEMU) << "Guest layout of" << vmName << "puts display 2 at" << position;
            auto config = KSharedConfig::openConfig(u"kemurc"_s);
            KConfigGroup geometryGroup = config->group(u"ViewerState"_s).group(vmName);
            geometryGroup.writeEntry(u"DetectedSecondaryX"_s, position.x());
            geometryGroup.writeEntry(u"DetectedSecondaryY"_s, position.y());
            Utils::syncConfig(*config);
        });
        connect(state.mouseMapping.get(), &MultiheadMouseMapping::layoutDetectionFailed, this, [this, vmName] {
            qCInfo(KEMU) << "Guest layout of" << vmName << "not detected";
            auto *rt = m_runtimeManager->runtime(vmName);
            if (rt && rt->viewer && rt->viewer->window && rt->viewer->mouseMapping
                && rt->viewer->mouseMapping->secondaryPlacement() == MultiheadMouseMapping::SecondaryPlacement::Automatic)
                rt->viewer->window->showLayoutDetectionFailed();
        });

        const VmEntry *cfgEntry = veModel->entryByName(vmName);
        const bool hasUsbController = cfgEntry && cfgEntry->config.usbController() != VMSpecs::UsbController::None;
        const ViewerDevicePrefs viewerPrefs = loadViewerPrefs(vmName);

        // --- Audio listeners (created up front, registered async below) ---
        state.audioOut = new QemuAudioListener(this);
        state.audioIn = new QemuAudioInListener(this);

        // --- Viewer window ---
        state.window =
            new DbusViewerWindow(state.displayListener, ctrl, consolePath, state.audioOut, state.audioIn, false, false, hasUsbController, viewerPrefs, nullptr);
        state.window->displayWidget()->setMultiheadMouseMapping(state.mouseMapping, 0);
        state.window->displayWidget()->setCursorPositionIsImageOrigin(cfgEntry && cfgEntry->config.gpuType() == VMSpecs::GpuType::Virtio);
        state.window->setGuestResizeSupported(cfgEntry && cfgEntry->config.gpuType() == VMSpecs::GpuType::Virtio);
        if (cfgEntry && cfgEntry->startedAt.secsTo(QDateTime::currentDateTime()) < 60)
            state.window->guestRestarted();
        // kemu-agent: the clipboard, and where the guest put its monitors.
        connect(state.mouseMapping.get(), &MultiheadMouseMapping::agentLayoutChanged, state.window, &DbusViewerWindow::setDisplayLayoutFromAgent);
        if (KemuAgentClient *agent = m_runtimeManager->runtimeFor(vmName).kemuAgent) {
            state.window->setKemuAgent(agent);
            state.mouseMapping->setAgentLayout(agent->layout());
            connect(agent,
                    &KemuAgentClient::layoutChanged,
                    state.mouseMapping.get(),
                    [mapping = state.mouseMapping.get(), agent = QPointer<KemuAgentClient>(agent)] {
                        if (agent)
                            mapping->setAgentLayout(agent->layout());
                    });
        }
        // kemu-agent runs in Linux guests only; "Other" may well be one.
        if (cfgEntry) {
            switch (cfgEntry->config.osFamily()) {
            case VMSpecs::OsFamily::Windows:
                state.window->setKemuAgentUnsupported(i18nc("@info:tooltip", "Clipboard sharing is not available for Windows guests yet"));
                break;
            case VMSpecs::OsFamily::BSD:
                state.window->setKemuAgentUnsupported(i18nc("@info:tooltip", "Clipboard sharing is not available for BSD guests yet"));
                break;
            case VMSpecs::OsFamily::DOS:
                state.window->setKemuAgentUnsupported(i18nc("@info:tooltip", "Clipboard sharing is not available for DOS guests"));
                break;
            case VMSpecs::OsFamily::Linux:
            case VMSpecs::OsFamily::Other:
                break;
            }
            state.window->setAgentMediumUnavailable(agentMediumBlocker(cfgEntry->config));
        }
        state.window->setWindowTitle(cfgEntry && cfgEntry->discardsChanges ? i18nc("@title:window VM name", "%1 – Rollback Mode", vmName) : vmName);
        state.window->setAttribute(Qt::WA_DeleteOnClose, false);
        state.window->setStatusBarShown(viewerStatusBarShown());
        setVmWindowIcon(state.window, cfgEntry);
        connect(state.window, &DbusViewerWindow::statusBarShownChanged, this, &MainWindow::setViewerStatusBarShown);
        state.window->show();

        // --- Teardown triggers ---
        // QEMU's display or control connection dropped. Deferred, because
        // both signals are emitted from within the connection's own dispatch.
        connect(state.displayListener, &QemuDisplayListener::connectionLost, this, [this, vmName]() {
            QTimer::singleShot(0, this, [this, vmName] {
                stopDbusViewer(vmName);
            });
        });
        connect(ctrl, &QemuControlConnection::connectionLost, this, [this, vmName]() {
            QTimer::singleShot(0, this, [this, vmName] {
                stopDbusViewer(vmName);
            });
        });

        // When the user closes the viewer window, keep QEMU running,
        // mark the VM as headless and tear down the per-viewer D-Bus
        // listeners so the user can reconnect later.
        //
        // QueuedConnection: the slot must run AFTER closeEvent() has
        // fully returned, otherwise stopDbusViewer() would delete the
        // window from within its own event handler.
        connect(
            state.window,
            &DbusViewerWindow::viewerClosed,
            this,
            [this, vmName]() {
                if (!m_runtimeManager->hasViewer(vmName))
                    return; // already torn down (shutdown path / connectionLost)

                if (m_runtimeManager->hasLiveQemu(vmName))
                    veModel->setHeadless(vmName, true);

                stopDbusViewer(vmName);

                if (selectedVmName() == vmName) {
                    updateDetails();
                    updateActionStates();
                }
            },
            Qt::QueuedConnection);

        connect(state.window, &DbusViewerWindow::shutdownRequested, this, [this, vmName] {
            shutdownVMByName(vmName);
        });

        connect(state.window, &DbusViewerWindow::resetRequested, this, [this, vmName] {
            resetVMByName(vmName);
        });

        connect(state.window, &DbusViewerWindow::powerOffRequested, this, [this, vmName] {
            powerOffVMByName(vmName);
        });

        connect(state.window, &DbusViewerWindow::snapshotManagerRequested, this, [this, vmName] {
            manageSnapshotsForVm(vmName);
        });

        connect(state.window, &DbusViewerWindow::shutdownHostWithGuestToggled, this, [this, vmName](bool armed) {
            setShutdownHostWithGuest(vmName, armed);
        });

        connect(state.window, &DbusViewerWindow::inhibitStateChanged, this, [this]() {
            updateSessionInhibitors();
        });

        connect(state.window, &DbusViewerWindow::devicePrefsChanged, this, [this, vmName](const ViewerDevicePrefs &p) {
            saveViewerPrefs(vmName, p);
        });

        connect(state.window, &DbusViewerWindow::networkLinkChangeRequested, this, [this, vmName](bool up) {
            auto *win = m_runtimeManager->viewerWindow(vmName);
            if (!win)
                return;
            QPointer<DbusViewerWindow> viewer = win;

            const VmEntry *entry = veModel->entryByName(vmName);
            if (!entry || !entry->qmpClient || !entry->qmpClient->isConnected()) {
                viewer->setNetworkLinkState(!up, false); // revert, keep the stored pref
                KMessageBox::error(viewer, monitorNotReadyText(vmName));
                return;
            }

            entry->qmpClient->setNetworkLink(KEMUConst::NetdevId, up, [viewer, up](QMPResult res) {
                if (!viewer)
                    return; // viewer closed while QEMU was answering
                if (!res.success) {
                    viewer->setNetworkLinkState(!up, false);
                    KMessageBox::error(viewer, i18n("Could not change the network link state: %1", res.errorMessage));
                    return;
                }
                viewer->setNetworkLinkState(up);
            });
        });

        connect(state.window, &DbusViewerWindow::changeIsoRequested, this, [this, vmName] {
            changeISOForVm(vmName);
        });
        connect(state.window, &DbusViewerWindow::ejectIsoRequested, this, [this, vmName] {
            ejectISOForVm(vmName);
        });
        connect(state.window, &DbusViewerWindow::insertAgentMediumRequested, this, [this, vmName] {
            insertAgentMediumForVm(vmName);
        });
        connect(state.window, &DbusViewerWindow::changeFloppyRequested, this, [this, vmName] {
            changeFloppyForVm(vmName);
        });
        connect(state.window, &DbusViewerWindow::ejectFloppyRequested, this, [this, vmName] {
            ejectFloppyForVm(vmName);
        });

        // USB submenu population: reuse the existing enumerator path.
        if (QMenu *usbMenu = state.window->usbMenu()) {
            connect(usbMenu, &QMenu::aboutToShow, this, [this, vmName, usbMenu] {
                populateUsbMenuFor(vmName, usbMenu);
            });
        }

        m_runtimeManager->runtimeFor(vmName).viewer = state;
        connect(state.window, &DbusViewerWindow::secondaryPlacementChanged, this, [this, vmName](MultiheadMouseMapping::SecondaryPlacement placement) {
            auto *rt = m_runtimeManager->runtime(vmName);
            if (!rt || !rt->viewer || !rt->viewer->mouseMapping)
                return;
            rt->viewer->mouseMapping->setSecondaryPlacement(placement);
            auto config = KSharedConfig::openConfig(u"kemurc"_s);
            KConfigGroup geometryGroup = config->group(u"ViewerState"_s).group(vmName);
            geometryGroup.writeEntry(u"SecondaryPlacement"_s, int(placement));
            Utils::syncConfig(*config);
            updateDbusDisplayMenu(vmName);
        });
        connect(state.window, &DbusViewerWindow::secondaryPositionChanged, this, [this, vmName](const QPoint &position) {
            auto *rt = m_runtimeManager->runtime(vmName);
            if (!rt || !rt->viewer || !rt->viewer->mouseMapping)
                return;
            rt->viewer->mouseMapping->setSecondaryPosition(position);
            rt->viewer->mouseMapping->setSecondaryPlacement(MultiheadMouseMapping::SecondaryPlacement::Custom);
            auto config = KSharedConfig::openConfig(u"kemurc"_s);
            KConfigGroup geometryGroup = config->group(u"ViewerState"_s).group(vmName);
            geometryGroup.writeEntry(u"SecondaryPlacement"_s, int(MultiheadMouseMapping::SecondaryPlacement::Custom));
            geometryGroup.writeEntry(u"SecondaryX"_s, position.x());
            geometryGroup.writeEntry(u"SecondaryY"_s, position.y());
            Utils::syncConfig(*config);
            updateDbusDisplayMenu(vmName);
        });
        connect(state.window, &DbusViewerWindow::subDisplayToggled, this, [this, vmName](uint consoleId, bool open) {
            if (open)
                openDbusSubDisplay(vmName, consoleId);
            else
                closeDbusSubDisplay(vmName, consoleId);
        });
        veModel->setHeadless(vmName, false);

        ctrl->subscribeSignal(QString(KemuDbusDisplayConst::VmPath),
                              u"org.freedesktop.DBus.Properties"_s,
                              u"PropertiesChanged"_s,
                              [this, vmName, ctrl = QPointer<QemuControlConnection>(ctrl)](GVariant *parameters) {
                                  if (!ctrl || !g_variant_is_of_type(parameters, G_VARIANT_TYPE("(sa{sv}as)")))
                                      return;
                                  const gchar *iface = nullptr;
                                  g_variant_get_child(parameters, 0, "&s", &iface);
                                  if (g_strcmp0(iface, "org.qemu.Display1.VM") == 0)
                                      refreshDbusDisplayConsoles(vmName, ctrl);
                              });
        refreshDbusDisplayConsoles(vmName, ctrl);

        pushMediaStateToViewer(vmName);
        pushNetworkStateToViewer(vmName);
        pushGuestAgentStateToViewer(vmName);
        pushGraphicsStateToViewer(vmName);
        pushHostShutdownStateToViewer(vmName);

        // Audio: asynchronous registration chain (see
        // registerAudioListeners); runs against the map entry, so it
        // must come after the insert above.
        registerAudioListeners(vmName);

        updateSessionInhibitors();
        if (selectedVmName() == vmName)
            updateActionStates();
    });
}

namespace
{
// Where the window of an additional display was left, per VM and head.
QString subDisplayKey(uint head, const QString &name)
{
    return u"Display%1%2"_s.arg(head + 1).arg(name);
}

void saveSubDisplayPlacement(const QString &vmName, uint head, const DbusViewerSubWindow::Placement &placement)
{
    auto config = KSharedConfig::openConfig(u"kemurc"_s);
    KConfigGroup group = config->group(u"ViewerState"_s).group(vmName);
    group.writeEntry(subDisplayKey(head, u"Geometry"_s), placement.geometry);
    group.writeEntry(subDisplayKey(head, u"Screen"_s), placement.screenName);
    group.writeEntry(subDisplayKey(head, u"Fullscreen"_s), placement.fullscreen);
    Utils::syncConfig(*config);
}

DbusViewerSubWindow::Placement loadSubDisplayPlacement(const QString &vmName, uint head)
{
    const auto config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup group = config->group(u"ViewerState"_s).group(vmName);
    DbusViewerSubWindow::Placement placement;
    placement.geometry = group.readEntry(subDisplayKey(head, u"Geometry"_s), QRect());
    placement.screenName = group.readEntry(subDisplayKey(head, u"Screen"_s), QString());
    placement.fullscreen = group.readEntry(subDisplayKey(head, u"Fullscreen"_s), false);
    return placement;
}
} // namespace

void MainWindow::refreshDbusDisplayConsoles(const QString &vmName, QemuControlConnection *ctrl)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer || rt->viewer->ctrl != ctrl)
        return;

    const quint64 generation = ++rt->viewer->consoleDiscoveryGeneration;
    QemuDisplayConsoles::discoverAsync(
        ctrl,
        [this, vmName, ctrl = QPointer<QemuControlConnection>(ctrl), generation](const QList<QemuDisplayConsole> &consoles, const QString &error) {
            auto *rt = m_runtimeManager->runtime(vmName);
            if (!ctrl || !rt || !rt->viewer || rt->viewer->ctrl != ctrl || rt->viewer->consoleDiscoveryGeneration != generation)
                return;
            if (!error.isEmpty()) {
                qCWarning(KEMU) << "Display console discovery failed:" << error;
                return;
            }

            auto &displays = rt->viewer->subDisplays;
            QHash<guint, VmRuntimeInfo::SubDisplayState> updated;
            for (const auto &console : QemuDisplayConsoles::additionalConsoles(consoles)) {
                auto state = displays.value(console.id);
                state.console = console;
                updated.insert(console.id, state);
            }
            for (auto it = displays.cbegin(); it != displays.cend(); ++it) {
                if (updated.contains(it.key()))
                    continue;
                if (it->window) {
                    disconnect(it->window, &DbusViewerSubWindow::viewerClosed, this, nullptr);
                    it->window->close();
                    it->window->deleteLater();
                }
                if (it->listener)
                    it->listener->deleteLater();
                if (rt->viewer->mouseMapping)
                    rt->viewer->mouseMapping->removeDisplay(it->console.head);
            }
            displays = std::move(updated);
            updateDbusDisplayMenu(vmName);
            QList<guint> toOpen;
            for (auto it = displays.cbegin(); it != displays.cend(); ++it) {
                if (it->wanted && !it->window && !it->registering)
                    toOpen.append(it.key());
            }
            for (guint id : toOpen)
                openDbusSubDisplay(vmName, id);
        });
}

void MainWindow::updateDbusDisplayMenu(const QString &vmName)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer || !rt->viewer->window)
        return;

    QList<QemuDisplayConsole> consoles;
    QSet<uint> openDisplays;
    for (auto it = rt->viewer->subDisplays.cbegin(); it != rt->viewer->subDisplays.cend(); ++it) {
        consoles.append(it->console);
        if (it->wanted && (it->window || it->registering))
            openDisplays.insert(it.key());
    }
    QemuDisplayConsoles::sortByHead(consoles);
    QList<QPair<uint, uint>> displays;
    for (const auto &console : consoles)
        displays.append({console.id, console.head});
    rt->viewer->window->setAdditionalDisplays(displays, openDisplays);
    if (rt->viewer->mouseMapping) {
        rt->viewer->window->setSecondaryDisplayPlacement(rt->viewer->mouseMapping->secondaryPlacement());
        rt->viewer->window->setSecondaryDisplayPosition(rt->viewer->mouseMapping->secondaryPosition());
    }
}

void MainWindow::openDbusSubDisplay(const QString &vmName, guint consoleId)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer || !rt->viewer->window || !rt->viewer->ctrl || !m_runtimeManager->hasLiveQemu(vmName))
        return;

    auto it = rt->viewer->subDisplays.find(consoleId);
    if (it == rt->viewer->subDisplays.end())
        return;
    it->wanted = true;
    if (it->window) {
        it->window->raise();
        it->window->activateWindow();
        updateDbusDisplayMenu(vmName);
        return;
    }
    if (it->registering)
        return;

    it->registering = true;
    it->registrationGeneration = ++rt->viewer->subDisplayRegistrationGeneration;
    const quint64 registrationGeneration = it->registrationGeneration;
    QPointer<QemuControlConnection> ctrl = rt->viewer->ctrl;
    const QString consolePath = it->console.path();
    const uint head = it->console.head;
    updateDbusDisplayMenu(vmName);

    registerDbusDisplayListener(
        ctrl,
        consolePath,
        [this, vmName, consoleId, ctrl, registrationGeneration, consolePath, head](QemuDisplayListener *listener, const QString &error) {
            auto *rt = m_runtimeManager->runtime(vmName);
            if (!ctrl || !rt || !rt->viewer || rt->viewer->ctrl != ctrl || !m_runtimeManager->hasLiveQemu(vmName)
                || !rt->viewer->subDisplays.contains(consoleId) || rt->viewer->subDisplays[consoleId].registrationGeneration != registrationGeneration) {
                if (listener)
                    listener->deleteLater();
                return;
            }

            auto &subDisplay = rt->viewer->subDisplays[consoleId];
            subDisplay.registering = false;
            if (!subDisplay.wanted || !listener) {
                if (listener)
                    listener->deleteLater();
                if (!listener) {
                    subDisplay.wanted = false;
                    qCWarning(KEMU) << "Additional display registration failed:" << consolePath << error;
                }
                updateDbusDisplayMenu(vmName);
                return;
            }

            subDisplay.listener = listener;
            subDisplay.lastUiInfo = {};
            subDisplay.window = new DbusViewerSubWindow(listener, ctrl, consolePath);
            subDisplay.window->displayWidget()->setMultiheadMouseMapping(rt->viewer->mouseMapping, head);
            const VmEntry *cfgEntry = veModel->entryByName(vmName);
            subDisplay.window->displayWidget()->setCursorPositionIsImageOrigin(cfgEntry && cfgEntry->config.gpuType() == VMSpecs::GpuType::Virtio);
            subDisplay.window->setWindowTitle(i18n("%1 – Display %2", vmName, head + 1));
            setVmWindowIcon(subDisplay.window, cfgEntry);
            subDisplay.window->setAttribute(Qt::WA_DeleteOnClose, false);
            connect(
                subDisplay.window,
                &DbusViewerSubWindow::viewerClosed,
                this,
                [this, vmName, consoleId, window = QPointer<DbusViewerSubWindow>(subDisplay.window)] {
                    auto *rt = m_runtimeManager->runtime(vmName);
                    if (rt && rt->viewer && rt->viewer->subDisplays.contains(consoleId) && rt->viewer->subDisplays[consoleId].window == window)
                        closeDbusSubDisplay(vmName, consoleId);
                },
                Qt::QueuedConnection);
            connect(listener, &QemuDisplayListener::connectionLost, this, [this, vmName, consoleId, listener = QPointer<QemuDisplayListener>(listener)] {
                QTimer::singleShot(0, this, [this, vmName, consoleId, listener] {
                    auto *rt = m_runtimeManager->runtime(vmName);
                    if (rt && rt->viewer && rt->viewer->subDisplays.contains(consoleId) && rt->viewer->subDisplays[consoleId].listener == listener)
                        closeDbusSubDisplay(vmName, consoleId);
                });
            });
            // Display 1 may just be going back to its initial resolution, and
            // Linux loses a monitor change that comes while it handles another.
            QTimer::singleShot(1000, this, [this, vmName] {
                plugDbusSubDisplays(vmName);
            });
            connect(subDisplay.window, &DbusViewerSubWindow::mainWindowRequested, this, [this, vmName] {
                auto *rt = m_runtimeManager->runtime(vmName);
                if (!rt || !rt->viewer || !rt->viewer->window)
                    return;
                QWidget *mainViewer = rt->viewer->window;
                if (mainViewer->isMinimized())
                    mainViewer->showNormal();
                mainViewer->raise();
                mainViewer->activateWindow();
            });
            subDisplay.window->restorePlacement(loadSubDisplayPlacement(vmName, head));
            subDisplay.window->setStatusBarShown(subDisplayStatusBarShown());
            connect(subDisplay.window, &DbusViewerSubWindow::statusBarShownChanged, this, &MainWindow::setSubDisplayStatusBarShown);
            subDisplay.window->show();
            updateDbusDisplayMenu(vmName);
        });
}

// The size becomes the preferred mode in the EDID virtio-gpu reports for the
// head, and guests remember monitor settings by EDID. Plug the head once with
// the initial resolution instead of following the guest; every SetUIInfo
// also hotplugs the monitor in the guest.
void MainWindow::plugDbusSubDisplays(const QString &vmName)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer || !rt->viewer->mouseMapping || !rt->viewer->ctrl)
        return;

    auto &state = *rt->viewer;
    const QSize size = Utils::defaultDisplayResolution();
    const QSize primarySize = state.mouseMapping->displaySize(0).isEmpty() ? size : state.mouseMapping->displaySize(0);
    const QRect geometry =
        MultiheadMouseMapping::secondaryGeometry(primarySize, size, state.mouseMapping->secondaryPlacement(), state.mouseMapping->secondaryPosition());

    for (auto it = state.subDisplays.begin(); it != state.subDisplays.end(); ++it) {
        if (!it->window || !it->listener || it->console.head != 1 || !it->lastUiInfo.isEmpty())
            continue;
        it->lastUiInfo = geometry;
        QemuDisplayConsoles::setUiInfoAsync(state.ctrl, it->console.path(), geometry);
    }
}

void MainWindow::closeDbusSubDisplay(const QString &vmName, guint consoleId)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer)
        return;

    auto it = rt->viewer->subDisplays.find(consoleId);
    if (it == rt->viewer->subDisplays.end())
        return;
    it->wanted = false;
    if (it->window) {
        disconnect(it->window, &DbusViewerSubWindow::viewerClosed, this, nullptr);
        saveSubDisplayPlacement(vmName, it->console.head, it->window->placement());
        it->window->displayWidget()->setMultiheadMouseMapping({}, it->console.head);
        it->window->close();
        it->window->deleteLater();
        it->window = nullptr;
    }
    if (it->listener) {
        it->listener->deleteLater();
        it->listener = nullptr;
    }

    // Unplug the head, or the guest keeps placing windows and the pointer
    // on a monitor nobody can see.
    if (!it->lastUiInfo.isEmpty() && rt->viewer->ctrl)
        QemuDisplayConsoles::setUiInfoAsync(rt->viewer->ctrl, it->console.path(), QRect());
    it->lastUiInfo = {};
    if (rt->viewer->mouseMapping)
        rt->viewer->mouseMapping->removeDisplay(it->console.head);
    updateDbusDisplayMenu(vmName);
}

void MainWindow::stopDbusViewer(const QString &vmName)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer)
        return;

    const VmRuntimeInfo::ViewerState state = *rt->viewer;
    rt->viewer.reset();

    for (const auto &subDisplay : state.subDisplays) {
        if (subDisplay.window) {
            disconnect(subDisplay.window, &DbusViewerSubWindow::viewerClosed, this, nullptr);
            saveSubDisplayPlacement(vmName, subDisplay.console.head, subDisplay.window->placement());
            subDisplay.window->close();
            subDisplay.window->deleteLater();
        }
        if (subDisplay.listener)
            subDisplay.listener->deleteLater();
    }
    if (state.window) {
        disconnect(state.window, &DbusViewerWindow::viewerClosed, this, nullptr);
        state.window->close();
        state.window->deleteLater();
    }
    if (state.audioOut)
        state.audioOut->deleteLater();
    if (state.audioIn)
        state.audioIn->deleteLater();
    if (state.displayListener)
        state.displayListener->deleteLater();
    if (state.ctrl)
        state.ctrl->deleteLater();

    updateSessionInhibitors();
    if (selectedVmName() == vmName)
        updateActionStates();
}

void MainWindow::registerAudioListeners(const QString &vmName)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->viewer || !rt->viewer->ctrl)
        return;
    QemuControlConnection *ctrl = rt->viewer->ctrl.data();

    const int outFd = rt->viewer->audioOut->createSocketPair();
    if (outFd >= 0) {
        ctrl->callWithFd(KemuDbusDisplayConst::AudioPath,
                         KemuDbusDisplayConst::AudioIface,
                         u"RegisterOutListener"_s,
                         outFd,
                         [this, vmName](bool ok, const QString &err) {
                             auto *rt = m_runtimeManager->runtime(vmName);
                             if (!rt || !rt->viewer)
                                 return;
                             if (!ok) {
                                 qCDebug(KEMU) << "RegisterOutListener not available:" << err;
                                 return;
                             }
                             if (rt->viewer->audioOut->connectListener() && rt->viewer->window)
                                 rt->viewer->window->audioOutReady();
                         });
    }

    const int inFd = rt->viewer->audioIn->createSocketPair();
    if (inFd >= 0) {
        ctrl->callWithFd(KemuDbusDisplayConst::AudioPath,
                         KemuDbusDisplayConst::AudioIface,
                         u"RegisterInListener"_s,
                         inFd,
                         [this, vmName](bool ok, const QString &err) {
                             auto *rt = m_runtimeManager->runtime(vmName);
                             if (!rt || !rt->viewer)
                                 return;
                             if (!ok) {
                                 qCDebug(KEMU) << "RegisterInListener not available:" << err;
                                 return;
                             }
                             if (rt->viewer->audioIn->connectListener() && rt->viewer->window)
                                 rt->viewer->window->audioInReady();
                         });
    }
}

bool MainWindow::requireTool(const ExternalTools::Tool tool)
{
    if (ExternalTools::instance().isAvailable(tool))
        return true;

    KMessageBox::error(this, i18n("%1 not found. Please set the path in Settings.", ExternalTools::displayName(tool)));
    return false;
}

bool MainWindow::requireTpmRekeyTools(const QString &vmName, QWidget *parent)
{
    if (TpmState::encryptionOf(getVmDir(vmName)) == TpmState::Encryption::NoState)
        return true;
    if (ExternalTools::instance().isAvailable({ExternalTools::Swtpm, ExternalTools::SwtpmIoctl}))
        return true;

    KMessageBox::error(parent,
                       i18n("The TPM state of '%1' is moved to the new password with swtpm and swtpm_ioctl, which were not found.\n\n"
                            "Install them (swtpm_ioctl comes with swtpm; on Debian, Ubuntu and Fedora in the package swtpm-tools) "
                            "or set their paths in Settings.",
                            vmName),
                       i18nc("@title:window", "TPM State Encryption"));
    return false;
}

bool MainWindow::requireUefiFirmware(const QString &vmPath, const VMConfig &config, QWidget *parent)
{
    const Utils::OvmfVarsResult result = Utils::ensureOvmfVars(QDir(vmPath), config.useSecureBoot());

    switch (result.status) {
    case Utils::OvmfVarsResult::Status::Present:
        return true;
    case Utils::OvmfVarsResult::Status::Created:
        if (result.keysMissing) {
            // Arch's edk2-ovmf, for one, ships no template with keys.
            KMessageBox::information(parent,
                                     i18n("The UEFI variable template found has no Microsoft keys enrolled. "
                                          "Secure Boot therefore stays in setup mode: the VM boots, but nothing is "
                                          "verified, and Windows reports Secure Boot as off.\n\n"
                                          "Some distributions ship a template with the keys, for example the "
                                          "'ovmf' package on Debian and Ubuntu. Settings → System → UEFI Firmware "
                                          "shows which template KEMU uses."),
                                     i18n("Note"));
        }
        return true;
    case Utils::OvmfVarsResult::Status::FirmwareMissing:
        KMessageBox::error(parent,
                           i18n("The UEFI firmware (OVMF) was not found. Please install 'edk2-ovmf' "
                                "or set the firmware path in Settings."),
                           i18n("UEFI Firmware Missing"));
        return false;
    case Utils::OvmfVarsResult::Status::CopyFailed:
        KMessageBox::error(parent,
                           i18n("Could not copy the UEFI variable store %1 into the folder of the virtual machine.", result.templatePath),
                           i18n("UEFI Firmware"));
        return false;
    }
    return false;
}

bool MainWindow::matchUefiVarsToSecureBoot(const QString &vmPath, const VMConfig &config, QWidget *parent)
{
    const QDir vmDir(vmPath);
    const Utils::OvmfVarsMismatch mismatch = Utils::ovmfVarsMismatch(vmDir, config.useSecureBoot());
    if (mismatch == Utils::OvmfVarsMismatch::None)
        return true;

    const QString tail = i18n(
        "KEMU can create the UEFI variables anew. That also resets the boot entries and firmware settings of the "
        "virtual machine; installed systems are usually found again through the default boot path. The current "
        "variables are kept as %1.",
        QString(KEMUConst::OvmfVarsBackupFileName));
    const QString text = mismatch == Utils::OvmfVarsMismatch::KeysWithoutSecureBoot
        ? i18n(
              "Secure Boot is off for '%1', but its UEFI variables still hold Secure Boot keys, so the firmware keeps checking "
              "signatures: systems that are not signed, such as Arch Linux's installer, do not start.",
              config.name())
        : i18n(
              "Secure Boot is on for '%1', but its UEFI variables hold no Secure Boot keys, so nothing is checked, and Windows "
              "reports Secure Boot as off. The new variables get the Microsoft keys.",
              config.name());
    // The answer is remembered per VM if the user asks for it.
    const QString dontAsk = u"UefiVarsSecureBoot_%1"_s.arg(config.uuid().isNull() ? config.name() : config.uuid().toString(QUuid::WithoutBraces));
    const auto answer = KMessageBox::questionTwoActionsCancel(parent,
                                                              text + u"\n\n"_s + tail,
                                                              i18nc("@title:window", "UEFI Variables"),
                                                              KGuiItem(i18n("Create Anew"), u"edit-reset"_s),
                                                              KGuiItem(i18n("Keep Them"), u"dialog-ok"_s),
                                                              KStandardGuiItem::cancel(),
                                                              dontAsk);
    if (answer == KMessageBox::Cancel)
        return false;
    if (answer != KMessageBox::PrimaryAction)
        return true;

    const Utils::OvmfVarsResult result = Utils::resetOvmfVars(vmDir, config.useSecureBoot());
    if (result.status != Utils::OvmfVarsResult::Status::Created) {
        KMessageBox::error(parent,
                           i18n("The UEFI variables of '%1' could not be created anew; the current ones are still in place.", config.name()),
                           i18nc("@title:window", "UEFI Variables"));
        return false;
    }
    statusBar()->showMessage(
        i18n("UEFI variables of '%1' created anew; the previous ones are in %2.", config.name(), QString(KEMUConst::OvmfVarsBackupFileName)));
    return true;
}

void MainWindow::setupActions()
{
    KActionCollection *ac = actionCollection();

    auto *actionNew = ac->addAction(u"vm_new"_s);
    actionNew->setIcon(QIcon::fromTheme(u"list-add"_s));
    actionNew->setText(i18n("New Virtual Machine…"));
    connect(actionNew, &QAction::triggered, this, &MainWindow::createNewVM);

    auto *actionStart = ac->addAction(u"vm_start"_s);
    actionStart->setIcon(QIcon::fromTheme(u"kt-start"_s));
    actionStart->setText(i18n("Start"));
    connect(actionStart, &QAction::triggered, this, &MainWindow::startVM);

    auto *actionStartHeadless = ac->addAction(u"vm_start_headless"_s);
    actionStartHeadless->setIcon(QIcon::fromTheme(u"system-run"_s));
    actionStartHeadless->setText(i18n("Start Headless"));
    connect(actionStartHeadless, &QAction::triggered, this, &MainWindow::startVMHeadless);

    auto *actionStartDiscard = ac->addAction(u"vm_start_discard"_s);
    actionStartDiscard->setIcon(QIcon::fromTheme(u"document-revert"_s));
    actionStartDiscard->setText(i18n("Start in Rollback Mode"));
    connect(actionStartDiscard, &QAction::triggered, this, &MainWindow::startVMDiscardingChanges);

    auto *actionStop = ac->addAction(u"vm_shutdown"_s);
    actionStop->setIcon(QIcon::fromTheme(u"system-shutdown"_s));
    actionStop->setText(i18n("Shut Down"));
    connect(actionStop, &QAction::triggered, this, &MainWindow::shutdownVM);

    auto *actionChangeISO = ac->addAction(u"vm_change_iso"_s);
    actionChangeISO->setIcon(QIcon::fromTheme(u"media-optical"_s));
    actionChangeISO->setText(i18n("ISO Image…"));
    connect(actionChangeISO, &QAction::triggered, this, &MainWindow::changeISO);

    auto *actionEjectISO = ac->addAction(u"vm_eject_iso"_s);
    actionEjectISO->setIcon(QIcon::fromTheme(u"media-eject"_s));
    actionEjectISO->setText(i18n("Eject ISO Image"));
    connect(actionEjectISO, &QAction::triggered, this, &MainWindow::ejectISO);

    auto *actionInsertAgentMedium = ac->addAction(u"vm_insert_agent_medium"_s);
    actionInsertAgentMedium->setIcon(QIcon::fromTheme(u"media-optical"_s));
    actionInsertAgentMedium->setText(i18n("Insert kemu-agent CD Image…"));
    connect(actionInsertAgentMedium, &QAction::triggered, this, &MainWindow::insertAgentMedium);

    auto *actionChangeFloppy = ac->addAction(u"vm_change_floppy"_s);
    actionChangeFloppy->setIcon(QIcon::fromTheme(u"media-floppy"_s));
    actionChangeFloppy->setText(i18n("Floppy Image…"));
    connect(actionChangeFloppy, &QAction::triggered, this, &MainWindow::changeFloppy);

    auto *actionEjectFloppy = ac->addAction(u"vm_eject_floppy"_s);
    actionEjectFloppy->setIcon(QIcon::fromTheme(u"media-eject"_s));
    actionEjectFloppy->setText(i18n("Eject Floppy Image"));
    connect(actionEjectFloppy, &QAction::triggered, this, &MainWindow::ejectFloppy);

    auto *actionReset = ac->addAction(u"vm_reset"_s);
    actionReset->setIcon(QIcon::fromTheme(u"system-reboot"_s));
    actionReset->setText(i18n("Reset"));
    connect(actionReset, &QAction::triggered, this, &MainWindow::resetVM);

    auto *actionPowerOff = ac->addAction(u"vm_poweroff"_s);
    actionPowerOff->setIcon(QIcon::fromTheme(u"process-stop"_s));
    actionPowerOff->setText(i18n("Power Off"));
    connect(actionPowerOff, &QAction::triggered, this, &MainWindow::powerOffVM);

    auto *actionShutdownHost = ac->addAction(u"vm_shutdown_host_with_guest"_s);
    actionShutdownHost->setIcon(QIcon::fromTheme(u"system-shutdown"_s));
    actionShutdownHost->setText(i18n("Shut Down Host with Guest"));
    actionShutdownHost->setCheckable(true);
    connect(actionShutdownHost, &QAction::triggered, this, [this](bool armed) {
        setShutdownHostWithGuest(selectedVmName(), armed);
    });

    auto *actionSaveState = ac->addAction(u"vm_save_state"_s);
    actionSaveState->setIcon(QIcon::fromTheme(u"document-save"_s));
    actionSaveState->setText(i18n("Save State"));
    actionSaveState->setToolTip(i18n("Save the complete running state to disk and stop the VM"));
    connect(actionSaveState, &QAction::triggered, this, &MainWindow::saveStateVM);

    auto *actionDiscardSavedState = ac->addAction(u"vm_discard_saved_state"_s);
    actionDiscardSavedState->setIcon(QIcon::fromTheme(u"edit-clear"_s));
    actionDiscardSavedState->setText(i18n("Discard Saved State"));
    actionDiscardSavedState->setToolTip(i18n("Delete the saved VM state so the VM boots normally next time"));
    connect(actionDiscardSavedState, &QAction::triggered, this, &MainWindow::discardSavedState);

    auto *actionEdit = ac->addAction(u"vm_edit"_s);
    actionEdit->setIcon(QIcon::fromTheme(u"document-edit"_s));
    actionEdit->setText(i18n("Edit…"));
    connect(actionEdit, &QAction::triggered, this, &MainWindow::editVM);

    auto *actionDelete = ac->addAction(u"vm_delete"_s);
    actionDelete->setIcon(QIcon::fromTheme(u"edit-delete"_s));
    actionDelete->setText(i18n("Delete"));
    connect(actionDelete, &QAction::triggered, this, &MainWindow::deleteVM);

    auto *actionClone = ac->addAction(u"vm_clone"_s);
    actionClone->setIcon(QIcon::fromTheme(u"edit-copy"_s));
    actionClone->setText(i18n("Clone…"));
    actionClone->setToolTip(i18n("Create a full or linked copy of this virtual machine"));
    connect(actionClone, &QAction::triggered, this, &MainWindow::cloneVM);

    auto *actionMakeIndependent = ac->addAction(u"vm_make_independent"_s);
    actionMakeIndependent->setIcon(QIcon::fromTheme(u"remove-link"_s));
    actionMakeIndependent->setText(i18n("Make Independent"));
    actionMakeIndependent->setToolTip(i18n("Copy the shared disk data into this linked clone, so that it no longer depends on its source"));
    connect(actionMakeIndependent, &QAction::triggered, this, &MainWindow::makeIndependent);

    auto *actionShrink = ac->addAction(u"vm_shrink"_s);
    actionShrink->setIcon(QIcon::fromTheme(u"edit-clear-history"_s));
    actionShrink->setText(i18n("Compact System Disk"));
    actionShrink->setToolTip(
        i18n("Rewrite the system disk image without unused blocks and without snapshots. Additional disks are "
             "compacted in their properties in the VM settings."));
    connect(actionShrink, &QAction::triggered, this, &MainWindow::shrinkDisk);

    auto *actionFreeBlocks = ac->addAction(u"vm_free_blocks"_s);
    actionFreeBlocks->setIcon(QIcon::fromTheme(u"edit-clear-all"_s));
    actionFreeBlocks->setText(i18n("Free Unused Blocks"));
    connect(actionFreeBlocks, &QAction::triggered, this, &MainWindow::freeUnusedBlocks);

    auto *snapshotsAction = actionCollection()->addAction(u"vm_manage_snapshots"_s);
    snapshotsAction->setIcon(QIcon::fromTheme(u"camera-photo"_s));
    snapshotsAction->setText(i18n("Manage Snapshots…"));
    snapshotsAction->setToolTip(i18n("Open the snapshot manager for this VM"));
    connect(snapshotsAction, &QAction::triggered, this, &MainWindow::manageSnapshots);

    auto *actionExport = ac->addAction(u"vm_export"_s);
    actionExport->setIcon(QIcon::fromTheme(u"document-export"_s));
    actionExport->setText(i18n("Export…"));
    actionExport->setToolTip(i18n("Export the virtual machine as a portable archive"));
    connect(actionExport, &QAction::triggered, this, &MainWindow::exportVM);

    auto *actionLauncher = ac->addAction(u"vm_launcher"_s);
    actionLauncher->setIcon(QIcon::fromTheme(u"application-menu"_s));
    actionLauncher->setText(i18n("Add to Application Menu"));
    actionLauncher->setToolTip(i18n("Start this virtual machine from the application menu, like an application of its own"));
    actionLauncher->setCheckable(true);
    connect(actionLauncher, &QAction::triggered, this, &MainWindow::toggleLauncher);

    auto *actionImport = ac->addAction(u"vm_import"_s);
    actionImport->setIcon(QIcon::fromTheme(u"document-import"_s));
    actionImport->setText(i18n("Import Virtual Machine…"));
    actionImport->setToolTip(i18n("Import a virtual machine from an archive"));
    connect(actionImport, &QAction::triggered, this, &MainWindow::importVM);

    auto *actionShowCmd = ac->addAction(u"vm_show_cmd"_s);
    actionShowCmd->setIcon(QIcon::fromTheme(u"utilities-terminal"_s));
    actionShowCmd->setText(i18n("Show QEMU Command…"));
    connect(actionShowCmd, &QAction::triggered, this, &MainWindow::showCommand);

    auto *actionScreenshot = ac->addAction(u"vm_screenshot"_s);
    actionScreenshot->setIcon(QIcon::fromTheme(u"spectacle"_s));
    actionScreenshot->setText(i18n("Save Screenshot…"));
    actionScreenshot->setToolTip(i18n("Capture and save a screenshot of the running VM"));
    connect(actionScreenshot, &QAction::triggered, this, &MainWindow::saveScreenshot);

    auto *actionReconnect = ac->addAction(u"vm_reconnect"_s);
    actionReconnect->setIcon(QIcon::fromTheme(u"view-fullscreen"_s));
    actionReconnect->setText(i18n("Show Display"));
    actionReconnect->setToolTip(i18n("Open the display of a running headless VM"));
    connect(actionReconnect, &QAction::triggered, this, &MainWindow::reconnectViewer);

    // USB passthrough submenu
    usbActionMenu = new KActionMenu(QIcon::fromTheme(u"drive-removable-media-usb"_s), i18n("&USB Devices"), this);
    ac->addAction(u"vm_usb_devices"_s, usbActionMenu);
    connect(usbActionMenu->menu(), &QMenu::aboutToShow, this, &MainWindow::onUsbMenuAboutToShow);

    // The common action on the button, its variants behind the arrow.
    const auto addSplitButton = [this](QAction *main, const QList<QAction *> &variants) {
        vmActionBar->addAction(main);
        auto *button = qobject_cast<QToolButton *>(vmActionBar->widgetForAction(main));
        if (!button)
            return;
        auto *menu = new QMenu(button);
        menu->addActions(variants);
        button->setMenu(menu);
        button->setPopupMode(QToolButton::MenuButtonPopup);
    };
    addSplitButton(actionStart, {actionStartHeadless, actionStartDiscard});
    addSplitButton(actionStop, {actionSaveState, actionPowerOff, actionReset});

    auto *mediaMenu = new KActionMenu(QIcon::fromTheme(u"media-optical"_s), i18n("Removable Media"), this);
    mediaMenu->setPopupMode(QToolButton::InstantPopup);
    mediaMenu->addAction(actionChangeISO);
    mediaMenu->addAction(actionEjectISO);
    mediaMenu->addSeparator();
    mediaMenu->addAction(actionChangeFloppy);
    mediaMenu->addAction(actionEjectFloppy);
    vmActionBar->addAction(mediaMenu);

    vmActionBar->addAction(snapshotsAction);
    auto *spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    vmActionBar->addWidget(spacer);
    vmActionBar->addAction(actionEdit);

    KStandardAction::preferences(this, &MainWindow::openSettings, ac);
    KStandardAction::configureNotifications(
        this,
        [this]() {
            KNotifyConfigWidget::configure(this);
        },
        ac);
    KStandardAction::quit(this, &MainWindow::quitApplication, ac);
}

void MainWindow::updateActionStates()
{
    const QString name = selectedVmName();
    const bool hasSelection = !name.isEmpty();

    const VmEntry *entry = hasSelection ? veModel->entryByName(name) : nullptr;
    const bool isRunning = entry && entry->state == VmEntry::State::Running;
    const bool isDeploying = entry && entry->state == VmEntry::State::Deploying;
    const bool isBusy = entry && entry->state != VmEntry::State::Stopped;

    const bool hasSaved = hasSelection && entry && entry->hasSavestateFile;
    const bool isSaving = entry && entry->state == VmEntry::State::Saving;
    const bool isSavedOnly = entry && entry->state == VmEntry::State::Saved;
    const bool hasDisk = entry && !entry->config.diskPath().isEmpty();
    // A frozen source must stay exactly as its linked clones saw it.
    const bool isFrozen = entry && entry->isFrozen();
    const bool isOrphan = entry && entry->linkedSourceMissing;
    const bool isLinkedClone = entry && entry->config.isLinkedClone();
    const QString linkBlocker = linkBlockReason(entry);
    // QEMU opens its monitor a moment after the start; what goes through it
    // waits until then, instead of failing with a message box.
    const bool monitorReady = isRunning && entry->qmpClient && entry->qmpClient->isConnected();
    const bool canChangeMedia = hasSelection && entry && !isFrozen && (entry->state == VmEntry::State::Stopped || monitorReady);

    // --- Configure action states ---
    // Always available: read-only while the VM is busy.
    QAction *editAction = actionCollection()->action(u"vm_edit"_s);
    editAction->setEnabled(hasSelection);
    if (isFrozen)
        editAction->setToolTip(i18n("Show the specification (read-only while linked clones depend on this VM)"));
    else
        editAction->setToolTip(isBusy ? i18n("Show the specification (read-only while the VM is busy)") : i18n("Edit the virtual machine's specification"));
    QAction *deleteAction = actionCollection()->action(u"vm_delete"_s);
    deleteAction->setEnabled(hasSelection && !isBusy && !isFrozen);
    deleteAction->setToolTip(isFrozen ? linkBlocker : QString());
    actionCollection()->action(u"vm_clone"_s)->setEnabled(hasSelection && !isBusy && !isOrphan);

    QAction *makeIndependentAction = actionCollection()->action(u"vm_make_independent"_s);
    makeIndependentAction->setVisible(isLinkedClone);
    makeIndependentAction->setEnabled(isLinkedClone && !isBusy && !isOrphan);
    actionCollection()->action(u"vm_show_cmd"_s)->setEnabled(hasSelection);

    // A VM can be started if it is not busy OR if it is currently in 'Saved' state (it will resume).
    QAction *startAction = actionCollection()->action(u"vm_start"_s);
    startAction->setEnabled(hasSelection && (!isBusy || isSavedOnly) && linkBlocker.isEmpty());
    startAction->setToolTip(linkBlocker);

    // The integrated viewer can attach later, so every VM may start headless.
    QAction *startHeadlessAction = actionCollection()->action(u"vm_start_headless"_s);
    startHeadlessAction->setEnabled(hasSelection && entry && (!isBusy || isSavedOnly) && linkBlocker.isEmpty());
    startHeadlessAction->setToolTip(linkBlocker);

    // Not from a saved state: discardBlockReason() tells why.
    const QString discardBlocker = linkBlocker.isEmpty() ? discardBlockReason(entry) : linkBlocker;
    QAction *startDiscardAction = actionCollection()->action(u"vm_start_discard"_s);
    startDiscardAction->setEnabled(hasSelection && entry && !isBusy && discardBlocker.isEmpty());
    startDiscardAction->setToolTip(discardBlocker.isEmpty()
                                       ? i18n("Start the VM, and discard what it changes on its disks, in its UEFI variables and in its TPM once it stops")
                                       : discardBlocker);

    actionCollection()->action(u"vm_shutdown"_s)->setEnabled(hasSelection && (monitorReady || isDeploying));
    actionCollection()->action(u"vm_reset"_s)->setEnabled(hasSelection && monitorReady);
    actionCollection()->action(u"vm_poweroff"_s)->setEnabled(hasSelection && (isRunning || isDeploying));

    const auto &caps = SandboxCapabilities::instance();
    const bool canPowerOffHost = caps.has(SandboxCapabilities::HostPowerOff);
    const VmRuntimeInfo *rt = (hasSelection && m_runtimeManager) ? m_runtimeManager->runtime(name) : nullptr;
    QAction *shutdownHostAction = actionCollection()->action(u"vm_shutdown_host_with_guest"_s);
    shutdownHostAction->setEnabled(isRunning && canPowerOffHost);
    shutdownHostAction->setChecked(isRunning && rt && rt->shutdownHostWithGuest);
    shutdownHostAction->setToolTip(canPowerOffHost ? i18n("Shut down the host once the guest has powered itself off. "
                                                          "Applies to the current run; the default is set in the VM's settings.")
                                                   : caps.unavailableReason(SandboxCapabilities::HostPowerOff));

    const QString saveStateBlocker = saveStateBlockReason(entry);
    auto *saveStateAction = actionCollection()->action(u"vm_save_state"_s);
    saveStateAction->setEnabled(isRunning && !isSaving && saveStateBlocker.isEmpty());
    saveStateAction->setToolTip(saveStateBlocker.isEmpty() ? i18n("Save the complete running state to disk and stop the VM")
                                                           : i18n("Saving the state is not possible while %1", saveStateBlocker));

    actionCollection()->action(u"vm_discard_saved_state"_s)->setEnabled(hasSaved && !isRunning && !isSaving);
    actionCollection()->action(u"vm_change_iso"_s)->setEnabled(canChangeMedia);
    actionCollection()->action(u"vm_eject_iso"_s)->setEnabled(canChangeMedia && !currentConfig.isoPath().isEmpty());
    {
        const QString blocker = hasSelection ? agentMediumBlocker(currentConfig) : QString();
        QAction *insertAgent = actionCollection()->action(u"vm_insert_agent_medium"_s);
        insertAgent->setEnabled(canChangeMedia && blocker.isEmpty());
        insertAgent->setToolTip(blocker.isEmpty() ? i18n("Insert a CD image with kemu-agent, which shares the clipboard and reports the monitor "
                                                         "layout of Linux guests")
                                                  : blocker);
    }
    actionCollection()->action(u"vm_change_floppy"_s)->setEnabled(canChangeMedia);
    actionCollection()->action(u"vm_eject_floppy"_s)->setEnabled(canChangeMedia && !currentConfig.floppyPath().isEmpty());
    actionCollection()->action(u"vm_shrink"_s)->setEnabled(hasSelection && !isBusy && linkBlocker.isEmpty());

    // The guest frees them itself, at the agent's request.
    {
        const VmRuntimeInfo *rt = hasSelection && m_runtimeManager ? m_runtimeManager->runtime(name) : nullptr;
        const bool agentConnected = rt && rt->guestAgent && rt->guestAgent->isConnected();
        const bool trimming = m_freeingBlocks.contains(name);
        QAction *freeBlocksAction = actionCollection()->action(u"vm_free_blocks"_s);
        freeBlocksAction->setEnabled(isRunning && agentConnected && !trimming);
        if (!isRunning)
            freeBlocksAction->setToolTip(i18n("Release the blocks the guest no longer uses in the disk images. Available while the VM runs."));
        else if (!agentConnected)
            freeBlocksAction->setToolTip(i18n("Needs the QEMU guest agent in the guest."));
        else
            freeBlocksAction->setToolTip(i18n("Let the guest release the blocks it no longer uses, so the disk images shrink on the host."));
    }

    // Snapshots must not be managed if the VM is in 'Saved' state.
    // Encrypted VMs: the dialog explains why a running one is read-only.
    const bool discards = entry && entry->discardsChanges;
    actionCollection()
        ->action(u"vm_manage_snapshots"_s)
        ->setEnabled(hasSelection && hasDisk && !isDeploying && !isSavedOnly && !discards && linkBlocker.isEmpty());

    actionCollection()->action(u"vm_export"_s)->setEnabled(hasSelection && !isBusy && !isOrphan);
    QAction *launcherAction = actionCollection()->action(u"vm_launcher"_s);
    launcherAction->setEnabled(hasSelection && entry && m_launcher);
    launcherAction->setChecked(hasSelection && m_launcher && m_launcher->has(name));
    actionCollection()->action(u"vm_import"_s)->setEnabled(true);
    const bool hasDbusViewer = hasSelection && entry && m_runtimeManager->hasViewer(name);
    // The viewer captures its own picture; screendump needs the monitor.
    actionCollection()->action(u"vm_screenshot"_s)->setEnabled(hasSelection && isRunning && (hasDbusViewer || (vmSupportsScreendump() && monitorReady)));

    // --- Additional UI states ---
    const bool hasUsbController = hasSelection && entry && entry->config.usbController() != VMSpecs::UsbController::None;
    usbActionMenu->setEnabled(hasUsbController && monitorReady);

    const bool canReconnect = (isRunning || isDeploying) && entry && !m_runtimeManager->hasViewer(entry->config.name());
    actionCollection()->action(u"vm_reconnect"_s)->setEnabled(hasSelection && canReconnect);
}

void MainWindow::activatePerfMonitorFor(const QString &vmName)
{
    if (selectedVmName() != vmName || !perfMonitor)
        return;

    const VmEntry *e = veModel->entryByName(vmName);
    if (!e)
        return;

    perfMonitor->setHistory(PerformanceMonitorWidget::Cpu, e->cpuHistory);
    perfMonitor->setHistory(PerformanceMonitorWidget::Ram, e->ramHistory);
    perfMonitor->setHistory(PerformanceMonitorWidget::Io, e->ioHistory);
    perfMonitor->setActive(true);
}

VmRuntimeManager::HelperResult MainWindow::reportingDone(const QString &vmName, std::function<void(bool)> done)
{
    return [this, vmName, done = std::move(done)](bool ok, const QString &error) {
        if (!ok && !error.isEmpty())
            KMessageBox::error(dialogParentFor(vmName), error);
        done(ok);
    };
}

QStringList MainWindow::existingVmNames() const
{
    const QDir dir = getVmBaseDir();
    QStringList names;
    const QStringList dirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &d : dirs) {
        if (QFile::exists(dir.filePath(d) + u"/config.json"_s))
            names << d;
    }
    return names;
}

void MainWindow::updateDetails()
{
    if (currentConfig.name().isEmpty()) {
        vmOverview->showPlaceholder(i18n("Select a virtual machine from the list or create a new one."));
        return;
    }

    const VmEntry *entry = veModel->entryByName(currentConfig.name());
    const bool isRunning = entry && entry->state == VmEntry::State::Running;
    const bool isHeadless = entry && entry->isHeadless;
    const bool isShrinking = entry && entry->state == VmEntry::State::Shrinking;
    const bool isFlattening = entry && entry->state == VmEntry::State::Flattening;
    const bool isExporting = entry && entry->state == VmEntry::State::Exporting;
    const bool isDeploying = entry && entry->state == VmEntry::State::Deploying;
    const bool isCloning = entry && entry->state == VmEntry::State::Cloning;

    if (perfMonitor) {
        // Deploying counts as live here, same as in hasLiveQemu(): QEMU is
        // running and the QMP performance timer is sampling it.
        const bool vmLive = entry && (entry->state == VmEntry::State::Running || entry->state == VmEntry::State::Deploying) && entry->qmpClient
            && entry->qmpClient->isPerformanceTimerActive();
        perfMonitor->setActive(vmLive);
    }

    using Tone = VmOverview::Tone;
    VmOverview::Content content;
    content.name = currentConfig.name();

    if (isRunning) {
        const auto pid = entry->qemuProcess ? entry->qemuProcess->processId() : 0;
        content.status = isHeadless ? i18n("Running headless") : i18n("Running");
        content.tone = Tone::Positive;
        content.statusLinks = u"<a href='copy-pid:%1' style='text-decoration: none;'>PID %1</a>"_s.arg(QString::number(pid));
        content.statusLinksToolTip = i18n("Click to copy PID");
    } else if (isShrinking) {
        content.status = i18n("Compacting Disk…");
        content.tone = Tone::Neutral;
    } else if (isFlattening) {
        content.status = i18n("Making Independent…");
        content.tone = Tone::Neutral;
    } else if (entry && (entry->state == VmEntry::State::Encrypting || entry->state == VmEntry::State::Decrypting)) {
        content.status = entry->state == VmEntry::State::Encrypting ? i18n("Encrypting…") : i18n("Decrypting…");
        content.tone = Tone::Neutral;
    } else if (isExporting) {
        content.status = i18n("Exporting…");
        content.tone = Tone::Neutral;
    } else if (isDeploying) {
        content.status = i18n("Deploying…");
        content.tone = Tone::Neutral;
    } else if (isCloning) {
        content.status = i18n("Cloning…");
        content.tone = Tone::Neutral;
    } else if (entry && entry->isFrozen()) {
        content.status = i18n("Frozen");
    } else if (entry && entry->linkedSourceMissing) {
        content.status = i18n("Source Missing");
        content.tone = Tone::Negative;
    } else {
        content.status = i18n("Stopped");
    }

    // VM header icon
    {
        const int targetSize = KEMUConst::DetailViewIconSize;
        const qreal dpr = vmOverview->devicePixelRatioF();
        const int devPx = qRound(targetSize * dpr);

        // Centered on a square canvas, whatever the aspect ratio.
        const auto squared = [devPx, dpr](const QPixmap &src) {
            QImage srcImg = src.toImage();
            srcImg.setDevicePixelRatio(1.0);
            const QImage scaled = srcImg.scaled(devPx, devPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);

            QPixmap canvas(devPx, devPx);
            canvas.fill(Qt::transparent);
            QPainter p(&canvas);
            p.drawImage((devPx - scaled.width()) / 2, (devPx - scaled.height()) / 2, scaled);
            p.end();
            canvas.setDevicePixelRatio(dpr);
            return canvas;
        };

        QString svgPath;
        if (currentConfig.iconSource() == VMConfig::IconSource::IconSet)
            svgPath = currentConfig.iconSetPath();

        if (!svgPath.isEmpty() && svgPath.endsWith(u".svg", Qt::CaseInsensitive)) {
            QSvgRenderer renderer(svgPath);
            if (renderer.isValid()) {
                QPixmap pix(devPx, devPx);
                pix.fill(Qt::transparent);
                QPainter painter(&pix);
                painter.setRenderHint(QPainter::Antialiasing);
                renderer.render(&painter);
                painter.end();
                content.icon = squared(pix);
            }
        }

        if (content.icon.isNull()) {
            const QPixmap pix = currentConfig.icon(targetSize).pixmap(QSize(devPx, devPx));
            if (!pix.isNull()) {
                content.icon = squared(pix);
            } else {
                content.icon = QPixmap(devPx, devPx);
                content.icon.fill(Qt::transparent);
                content.icon.setDevicePixelRatio(dpr);
            }
        }
    }

    QString osVal = VMConfig::toUIString(currentConfig.osFamily());
    if (!currentConfig.distroId().isEmpty() && currentConfig.distroId() != u"other"_s) {
        osVal += u" / "_s + m_imageDatabase.displayName(currentConfig.distroId());
    }
    const QString archVal = VMConfig::toUIString(currentConfig.architecture());

    // Below the status: what the guest agent reports while it answers,
    // otherwise the operating system as configured.
    content.system = osVal.toHtmlEscaped() + u"&nbsp;&nbsp;·&nbsp;&nbsp;"_s + archVal.toHtmlEscaped();
    if (isRunning || isDeploying) {
        const VmRuntimeInfo *rt = m_runtimeManager ? m_runtimeManager->runtime(currentConfig.name()) : nullptr;
        const GuestAgentClient *agent = rt ? rt->guestAgent.data() : nullptr;

        QString agentState;
        if (!agent)
            agentState = currentConfig.useGuestAgent() ? i18n("Guest agent: not available for this machine type") : i18n("Guest agent: switched off");
        else if (agent->status() == GuestAgentClient::Status::Waiting)
            agentState = i18n("Guest agent: not running in the guest");
        else if (agent->status() == GuestAgentClient::Status::Syncing)
            agentState = i18n("Guest agent: connecting…");
        else if (agent->status() == GuestAgentClient::Status::Unresponsive)
            agentState = i18n("Guest agent: not responding");

        const GuestAgentClient::GuestInfo info = agent && agent->isConnected() ? agent->guestInfo() : GuestAgentClient::GuestInfo{};
        if (!agent || !agent->isConnected() || (info.hostName.isEmpty() && info.addresses.isEmpty() && info.osName.isEmpty())) {
            content.systemToolTip = agentState;
        } else {
            QStringList parts;
            if (!info.hostName.isEmpty())
                parts << info.hostName.toHtmlEscaped();
            if (!info.addresses.isEmpty())
                parts << u"<a href=\"copy-ip:%1\" style=\"text-decoration: none;\">%1</a>"_s.arg(info.addresses.first().toHtmlEscaped());
            if (!info.osName.isEmpty())
                parts << info.osName.toHtmlEscaped();
            parts << archVal.toHtmlEscaped();

            QStringList tip;
            tip << (agent->version().isEmpty() ? i18n("Reported by the guest agent") : i18n("Reported by the guest agent %1", agent->version()));
            if (!info.addresses.isEmpty())
                tip << i18n("Click the address to copy it");
            if (info.addresses.size() > 1)
                tip << i18n("Addresses: %1", info.addresses.join(u", "_s));
            tip << i18n("Configured: %1", u"%1 · %2"_s.arg(osVal, archVal));

            content.system = parts.join(u"&nbsp;&nbsp;·&nbsp;&nbsp;"_s);
            // Plain text: Qt would take a guest's markup for rich text.
            content.systemToolTip = Qt::convertFromPlainText(tip.join(u'\n'));
        }
    }

    // Key figures, compared with the host.
    const int cores = currentConfig.cpuCoreCount();
    const int ramMb = currentConfig.ramMb();
    content.cpu = {u"cpu"_s, KeySpecs::coresText(cores), KeySpecs::cpuModelText(currentConfig.cpuModel()), KeySpecs::hostCpusText()};
    content.cpu.attention = KeySpecs::hostCpuCount() > 0 && cores > KeySpecs::hostCpuCount();
    content.memory = {u"memory"_s, KeySpecs::memoryText(ramMb), i18nc("@label key figure", "Memory"), KeySpecs::hostMemoryText()};
    content.memory.attention = KeySpecs::hostMemoryMib() > 0 && ramMb > KeySpecs::hostMemoryMib();
    content.cpu.id = u"cpu"_s;
    content.memory.id = u"memory"_s;

    // A disk's usage as share and text; the image header tells whether it is encrypted.
    const auto usageOf = [](const QemuImgProcess::ImageInfo &info) {
        return info.virtualSizeBytes > 0 ? std::clamp(double(info.actualSizeBytes) / double(info.virtualSizeBytes), 0.0, 1.0) : 0.0;
    };
    const auto usedText = [&usageOf](const QemuImgProcess::ImageInfo &info) {
        return i18n("%1 GB used (%2%)", QString::number(info.actualSizeGb(), 'f', 1), QString::number(usageOf(info) * 100, 'f', 0));
    };
    {
        const QString path = currentConfig.diskPath();
        const QemuImgProcess::ImageInfo info = diskInfoFor(path);
        const bool encrypted = DiskImageCheck::qcow2IsEncrypted(path);
        const QString facts = KeySpecs::diskFacts(currentConfig.diskInterface(), encrypted);
        content.systemDisk = {u"drive-harddisk"_s, i18n("Not available"), i18nc("@label key figure", "System disk"), facts};
        content.systemDisk.muted = !info.isValid;
        // A padlock, as the disk rows always had.
        content.systemDisk.emblemName = encrypted ? u"object-locked"_s : QString();
        if (info.isValid) {
            // The ring shows the share; the controller only fits the tool tip.
            content.systemDisk.value = KeySpecs::diskSizeText(KeySpecs::gibRoundedUp(info.virtualSizeBytes));
            content.systemDisk.detail = i18n("%1 GB used", QString::number(info.actualSizeGb(), 'f', 1));
            content.systemDisk.usage = usageOf(info);
            content.systemDisk.toolTip = i18nc("@info used space, then controller and state", "%1 · %2", usedText(info), facts);
        }
        content.systemDisk.id = u"disk:0"_s;
    }

    // Hardware: what the guest sees, a card each, the platform first.
    const VMSpecs::MachineType machineType = currentConfig.machineType();
    VmOverview::Card chipset{u"computer"_s, KeySpecs::chipsetText(machineType), i18n("Chipset"), KeySpecs::chipsetDetail(machineType)};
    chipset.toolTip = VMConfig::toUIString(machineType);
    chipset.id = u"chipset"_s;
    content.hardware << chipset;
    VmOverview::Card boot{u"security-high"_s,
                          VMConfig::firmwareToUIString(currentConfig.useUefi(), currentConfig.useSecureBoot()),
                          i18n("Boot and security"),
                          currentConfig.useTpm() ? i18n("TPM 2.0") : i18n("No TPM")};
    boot.id = u"boot"_s;
    content.hardware << boot;

    QString gpuVal = VMConfig::toUIString(currentConfig.gpuType());
    // Vulkan and the native context only where they take effect, like the
    // video memory below.
    const bool venus = QemuCommandBuilder::usesVenus(currentConfig);
    const bool nativeContext = QemuCommandBuilder::usesNativeContext(currentConfig);
    if (venus && nativeContext)
        gpuVal += i18n(" (3D, Native, Vulkan)");
    else if (nativeContext)
        gpuVal += i18n(" (3D, Native)");
    else if (venus)
        gpuVal += i18n(" (3D, Vulkan)");
    else if (currentConfig.gpu3dAcceleration())
        gpuVal += i18n(" (3D)");
    // The resolution follows the viewer window, so the card names the
    // graphics memory QEMU uses and the heads. With 3D acceleration, the host
    // GPU provides it; host blobs set how much the guest maps at once.
    QStringList displayFactList;
    const bool virgl = currentConfig.gpuType() == VMSpecs::GpuType::Virtio && currentConfig.gpu3dAcceleration();
    if (virgl && currentConfig.gpuHostBlobs() && QemuCommandBuilder::hostBlobsAvailable()) {
        const int mb = currentConfig.gpuHostmemMb();
        displayFactList << (mb < 1024 ? i18nc("@info video memory in MiB", "%1 MiB VRAM", mb) : i18nc("@info video memory in GiB", "%1 GiB VRAM", mb / 1024));
    } else if (virgl) {
        displayFactList << i18nc("@info video memory the host GPU provides as needed", "Automatic VRAM");
    } else {
        const int mb = VMConfig::normalizedVgaMemMb(currentConfig.gpuType(), currentConfig.gpuMemMb());
        displayFactList << i18nc("@info video memory in MiB", "%1 MiB VRAM", mb);
    }
    displayFactList << i18ncp("@info number of monitors", "%1 monitor", "%1 monitors", currentConfig.monitorCount());
    const QString displayFacts = displayFactList.join(u" · "_s);
    VmOverview::Card display{u"video-display"_s, gpuVal, i18n("Display"), displayFacts};
    display.id = u"display"_s;
    content.hardware << display;

    const bool hasNetwork = currentConfig.networkCard() != VMSpecs::NetworkCard::None;
    QStringList netFacts;
    if (hasNetwork) {
        netFacts << VMConfig::toUIString(currentConfig.networkMode());
        const QString vnet = currentConfig.virtualNetworkName();
        if (currentConfig.networkMode() == VMSpecs::NetworkMode::VirtualNetwork && !vnet.isEmpty()) {
            netFacts << vnet;
            if ((isRunning || isDeploying) && m_networkManager && m_networkManager->isRunning(vnet))
                netFacts << i18np("%1 VM connected", "%1 VMs connected", m_networkManager->connectedVmCount(vnet));
        }
        if (!currentConfig.portForwards().isEmpty())
            netFacts << i18np("%1 port forwarded", "%1 ports forwarded", currentConfig.portForwards().size());
    }
    VmOverview::Card network{u"network-wired"_s, VMConfig::toUIString(currentConfig.networkCard()), i18n("Network"), netFacts.join(u" · "_s)};
    network.muted = !hasNetwork;
    network.id = u"network"_s;
    content.hardware << network;

    VmOverview::Card sound{u"audio-card"_s, VMConfig::toUIString(currentConfig.audioDevice()), i18n("Sound")};
    sound.muted = currentConfig.audioDevice() == VMSpecs::AudioDevice::None;
    if (currentConfig.audioDevice() == VMSpecs::AudioDevice::Sb16) {
        const auto &sb = currentConfig.sb16Config();
        sound.detail = u"IRQ %1, DMA %2/%3, I/O 0x%4"_s.arg(sb.irq).arg(sb.dma).arg(sb.dma16).arg(sb.iobase, 0, 16);
    }
    sound.id = u"sound"_s;
    content.hardware << sound;

    VmOverview::Card usb{u"drive-removable-media-usb"_s, VMConfig::toUIString(currentConfig.usbController()), i18n("USB")};
    usb.muted = currentConfig.usbController() == VMSpecs::UsbController::None;
    usb.id = u"usb"_s;
    content.hardware << usb;

    // Media: the image names, the paths as tool tip. As in the media menu,
    // they change while the VM is stopped or running.
    const bool monitorReady = entry && entry->state == VmEntry::State::Running && entry->qmpClient && entry->qmpClient->isConnected();
    const bool canChangeMedia = entry && !entry->isFrozen() && (entry->state == VmEntry::State::Stopped || monitorReady);
    const auto mediaCard = [canChangeMedia](const QString &id, const QString &iconName, const QString &caption, const QString &path, const QString &empty) {
        VmOverview::Card card{iconName, path.isEmpty() ? empty : QFileInfo(path).fileName(), caption};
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
    VmOverview::Card cdrom = mediaCard(u"cdrom"_s, u"media-optical"_s, i18n("CD/DVD"), currentConfig.isoPath(), i18n("No disc inserted"));
    cdrom.dropSuffixes = {u"iso"_s};
    content.media << cdrom;
    // Only the PC chipsets have a floppy controller.
    if (machineType != VMSpecs::MachineType::Q35) {
        VmOverview::Card floppy = mediaCard(u"floppy"_s, u"media-floppy"_s, i18n("Floppy"), currentConfig.floppyPath(), i18n("No disk inserted"));
        floppy.dropSuffixes = {u"img"_s, u"ima"_s, u"flp"_s, u"vfd"_s};
        content.media << floppy;
    }

    // Wide cards for facts with much text.
    const QList<DiskConfig> extraDisks = currentConfig.extraDisks();
    for (qsizetype i = 0; i < extraDisks.size(); ++i) {
        const DiskConfig &disk = extraDisks.at(i);
        const QString path = getVmDir(currentConfig.name()).absoluteFilePath(disk.fileName);
        const QemuImgProcess::ImageInfo info = diskInfoFor(path);
        VmOverview::Card card{u"drive-harddisk"_s, disk.label.isEmpty() ? i18n("Hard Disk %1", i + 2) : disk.label};
        const bool encrypted = DiskImageCheck::qcow2IsEncrypted(path);
        card.emblemName = encrypted ? u"object-locked"_s : QString();
        const QString facts = KeySpecs::diskFacts(disk.diskInterface, encrypted);
        if (info.isValid) {
            card.caption = i18n("%1 GB, %2", QString::number(info.virtualSizeGb(), 'f', 1), facts);
            card.detail = usedText(info);
            card.usage = usageOf(info);
        } else {
            card.caption = facts;
            card.detail = i18n("Not available");
            card.attention = true;
        }
        card.id = u"disk:%1"_s.arg(i + 1);
        content.wide << card;
    }

    if (entry && entry->isFrozen()) {
        content.wide << VmOverview::Card{u"object-locked"_s, i18n("Linked Clones"), i18n("Frozen, used by %1", entry->linkedClones.join(u", "_s))};
    } else if (currentConfig.isLinkedClone()) {
        const bool missing = entry && entry->linkedSourceMissing;
        VmOverview::Card card{u"insert-link"_s,
                              i18n("Linked Clone"),
                              missing ? i18n("Based on %1 (missing)", currentConfig.linkedSourceName())
                                      : i18n("Based on %1", currentConfig.linkedSourceName())};
        card.attention = missing;
        content.wide << card;
    }

    if (!currentConfig.sharedPath().isEmpty()) {
        const QString protocol = (currentConfig.osFamily() == VMSpecs::OsFamily::Windows) ? i18n("virtio-fs") : i18n("9p (VirtFS)");
        const QString tag = currentConfig.sharedName().isEmpty() ? u"share"_s : currentConfig.sharedName();
        VmOverview::Card card{u"folder-network"_s, currentConfig.sharedPath(), i18n("Shared folder"), i18n("%1, Tag: %2", protocol, tag)};
        card.id = u"shared-folder"_s;
        card.toolTip = currentConfig.sharedPath();
        content.wide << card;
    }

    if (!currentConfig.portForwards().isEmpty()) {
        QStringList portLines;
        for (const auto &rule : currentConfig.portForwards())
            portLines << u"%1 %2 → %3"_s.arg(VMConfig::toString(rule.protocol).toUpper()).arg(rule.hostPort).arg(rule.guestPort);
        VmOverview::Card card{u"network-connect"_s, portLines.join(u", "_s), i18n("Port Forwarding")};
        card.toolTip = portLines.join(u'\n');
        card.id = u"port-forwarding"_s;
        content.wide << card;
    }

    // A card with an id and no menu leads to its setting. A busy or frozen VM
    // shows the settings read-only, so the hint says so.
    const bool settingsReadOnly = entry && (entry->isFrozen() || entry->state != VmEntry::State::Stopped);
    const QString settingsHint = settingsReadOnly ? i18n("Click to show it in the VM settings.") : i18n("Click to change it in the VM settings.");
    const auto addSettingsHint = [&settingsHint](VmOverview::Card &card) {
        if (card.id.isEmpty() || card.menu)
            return;
        card.toolTip = card.toolTip.isEmpty() ? settingsHint : card.toolTip + u'\n' + settingsHint;
    };
    for (VmOverview::Card *card : {&content.cpu, &content.memory, &content.systemDisk})
        addSettingsHint(*card);
    for (QList<VmOverview::Card> *cards : {&content.hardware, &content.media, &content.wide}) {
        for (VmOverview::Card &card : *cards)
            addSettingsHint(card);
    }

    vmOverview->setContent(content);
}

void MainWindow::onVmSelectionChanged()
{
    const QString name = selectedVmName();
    if (name.isEmpty()) {
        currentConfig = VMConfig();
    } else {
        currentConfig = loadVmConfig(getVmBaseDir().filePath(name));
    }
    updateDetails();
    updateActionStates();

    if (perfMonitor) {
        const VmEntry *entry = veModel->entryByName(name);
        if (entry && (entry->state == VmEntry::State::Running || entry->state == VmEntry::State::Deploying)) {
            perfMonitor->setHistory(PerformanceMonitorWidget::Cpu, entry->cpuHistory);
            perfMonitor->setHistory(PerformanceMonitorWidget::Ram, entry->ramHistory);
            perfMonitor->setHistory(PerformanceMonitorWidget::Io, entry->ioHistory);
            perfMonitor->setActive(true);
        } else {
            perfMonitor->clearHistory();
            perfMonitor->setActive(false);
        }
    }
}

void MainWindow::openSettings()
{
    openSettingsPage(SettingsDialog::Appearance);
}

void MainWindow::openSettingsPage(SettingsDialog::Page page, const QString &templatePackage)
{
    SettingsDialog dlg(this);
    dlg.setNetworkManager(m_networkManager);
    m_imageDatabase.load();
    dlg.setImageDatabase(&m_imageDatabase);
    dlg.setPage(page);
    if (!templatePackage.isEmpty())
        dlg.importTemplatePackage(templatePackage);
    if (dlg.exec() == QDialog::Accepted) {
        currentConfig = VMConfig();
        const QDir dir = getVmBaseDir();
        if (!dir.exists())
            dir.mkpath(u"."_s);
        loadVmList();
        onVmSelectionChanged();

        const bool perfEnabled = SettingsDialog::isPerformanceMonitorEnabled();
        if (perfMonitor)
            perfMonitor->setVisible(perfEnabled);
        m_runtimeManager->setPerfMonitoringEnabled(perfEnabled);

        updateSessionInhibitors();
        updateTrayIcon();
        if (m_trayIcon)
            m_trayIcon->refresh(); // the VM folder may have changed
    }
}

void MainWindow::saveVmConfig(const QString &vmPath, const VMConfig &config)
{
    QString error;
    if (!config.save(QDir(vmPath), &error)) {
        qCWarning(KEMU) << "Failed to write config.json:" << error;
        // Queued: the callers do not expect an event loop in here.
        QMetaObject::invokeMethod(
            this,
            [this, name = config.name(), error] {
                KMessageBox::error(dialogParentFor(name), i18n("The configuration of VM '%1' could not be saved: %2", name, error), i18n("Saving Failed"));
            },
            Qt::QueuedConnection);
    }

    if (!config.saveCustomIcon(vmPath)) {
        if (config.iconSource() == VMConfig::IconSource::Custom) {
            qCWarning(KEMU) << "Failed to save custom icon for" << config.name();
        }
    }

    generateShellScript(vmPath, config);
}

void MainWindow::generateShellScript(const QString &vmPath, const VMConfig &config)
{
    const QString sockPath = vmPath + u'/' + KEMUConst::QemuMonitorSocketFileName;

    const QemuNetworkContext netCtx = m_runtimeManager->createQemuNetworkContext(config);

    const VirtualNetwork net = (m_networkManager && config.networkMode() == VMSpecs::NetworkMode::VirtualNetwork)
        ? m_networkManager->network(config.virtualNetworkName())
        : VirtualNetwork{};

    const QString script = QemuCommandBuilder::buildShellScript(config, QDir(vmPath), sockPath, netCtx, net, true, SettingsDialog::qemuSeccompSandbox());

    QFile scriptFile(vmPath + u"/qemu.sh"_s);
    if (scriptFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        scriptFile.write(script.toUtf8());
        scriptFile.setPermissions(scriptFile.permissions() | QFile::ExeOwner | QFile::ExeUser);
    } else {
        qCWarning(KEMU) << "Failed to write qemu.sh:" << scriptFile.errorString();
    }
}

VMConfig MainWindow::loadVmConfig(const QString &vmPath) const
{
    QFile file(vmPath + u"/"_s + KEMUConst::VMConfigFileName);
    if (!file.open(QIODevice::ReadOnly)) {
        qCWarning(KEMU) << "Failed to read config.json:" << file.errorString();
        return {};
    }

    QJsonParseError error;
    VMConfig config = VMConfig::fromJson(QJsonDocument::fromJson(file.readAll(), &error).object());
    if (error.error != QJsonParseError::NoError)
        qCWarning(KEMU) << "Failed to parse" << file.fileName() << error.errorString();
    config.normalizePaths(QDir(vmPath));

    if (config.iconSource() == VMConfig::IconSource::Custom) {
        if (!config.loadCustomIcon(vmPath)) {
            qCWarning(KEMU) << "Failed to load custom icon for" << config.name();
        }
    }

    return config;
}

void MainWindow::loadVmList()
{
    m_diskInfoCache.clear();

    const QStringList folders = loadFolderNames();
    const QMap<QString, QString> assignments = loadFolderAssignments();
    veModel->reload(getVmBaseDir(), folders, assignments, [this](const QString &vmPath) {
        return loadVmConfig(vmPath);
    });

    QStringList macs = veModel->usedMacAddresses();
    for (const QString &name : veModel->vmNames()) {
        VmEntry *e = veModel->entryByName(name);
        // Without a name, config.json could not be read: do not overwrite it.
        if (!e || e->config.name().isEmpty())
            continue;
        if (e->config.networkCard() == VMSpecs::NetworkCard::None || !e->config.macAddress().isEmpty())
            continue;

        VMConfig healed = e->config;
        healed.ensureMacAddress(macs);
        macs << healed.macAddress();

        const QString vmPath = getVmDir(name).absolutePath();
        saveVmConfig(vmPath, healed);
        veModel->updateConfig(name, healed);
    }

    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const QStringList collapsed = config->group(u"Folders"_s).readEntry(u"collapsed"_s, QStringList());

    for (const QString &folder : veModel->folderNames()) {
        const QModelIndex idx = veModel->indexForFolder(folder);
        if (idx.isValid() && !collapsed.contains(folder))
            veTreeView->expand(idx);
    }

    statusBar()->showMessage(i18n("%1 virtual machine(s) found.", veModel->vmNames().size()));
}

bool MainWindow::vmSupportsScreendump() const
{
    return !currentConfig.gpu3dAcceleration() || currentConfig.gpuType() != VMSpecs::GpuType::Virtio;
}

QString MainWindow::saveStateBlockReason(const VmEntry *entry) const
{
    if (!entry)
        return {};

    // The state would resume on disks that never saw its changes.
    if (entry->discardsChanges)
        return i18n("its changes are discarded");

    if (!entry->config.sharedPath().isEmpty())
        return i18n("a shared folder is attached");

    if (!entry->attachedUsb.isEmpty())
        return i18n("a USB device is passed through");

    // The state file would hold the guest's memory in plain text, and QEMU
    // cannot store it inside encrypted images either.
    if (entry->config.isEncrypted())
        return i18n("the system disk is encrypted");

    // QEMU's NVMe controller cannot be migrated.
    const QList<DiskConfig> extraDisks = entry->config.extraDisks();
    if (entry->config.diskInterface() == VMSpecs::DiskInterface::Nvme || std::any_of(extraDisks.cbegin(), extraDisks.cend(), [](const DiskConfig &disk) {
            return disk.diskInterface == VMSpecs::DiskInterface::Nvme;
        }))
        return i18n("an NVMe disk is attached");

    // virtio-gpu cannot migrate its virgl state.
    const bool virgl = entry->config.gpu3dAcceleration() && entry->config.gpuType() == VMSpecs::GpuType::Virtio;
    if (virgl)
        return i18n("3D acceleration is enabled");

    return {};
}

void MainWindow::requestDiskKey(const QString &vmName, const QString &prompt, std::function<void(std::optional<QByteArray> key)> done, bool offerStore)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry) {
        done(std::nullopt);
        return;
    }
    if (!entry->config.isEncrypted()) {
        done(QByteArray());
        return;
    }

    // Chosen when the VM was created and not necessarily stored anywhere.
    if (const VmRuntimeInfo *rt = m_runtimeManager->runtime(vmName); rt && rt->deployment && !rt->deployment->diskKey.isEmpty()) {
        done(rt->deployment->diskKey);
        return;
    }

    const QString keyId = entry->config.diskKeyId();
    const QString imagePath = entry->config.diskPaths(getVmDir(vmName)).value(0);
    const QPointer<MainWindow> self(this);

    m_diskKeyStore->readKey(keyId, [this, self, vmName, keyId, imagePath, prompt, done, offerStore](bool found, const QString &stored) {
        if (!self)
            return;
        if (found) {
            done(stored.toUtf8());
            return;
        }

        const QPointer<DiskPasswordDialog> dialog = new DiskPasswordDialog(imagePath, offerStore && DiskKeyStore::isAvailable(), dialogParentFor(vmName));
        dialog->setPrompt(prompt);
        const bool accepted = dialog->exec() == QDialog::Accepted;
        if (!dialog || !self)
            return;
        const QString password = dialog->password();
        const bool keep = dialog->keepPassword();
        delete dialog;

        if (!accepted) {
            done(std::nullopt);
            return;
        }
        // Start first: a failure message must not hold the VM back.
        done(password.toUtf8());
        if (keep)
            storeDiskKeyInWallet(vmName, keyId, password, dialogParentFor(vmName));
    });
}

void MainWindow::storeDiskKeyInWallet(const QString &vmName, const QString &keyId, const QString &password, QWidget *parent, std::function<void(bool ok)> done)
{
    const QPointer<MainWindow> self(this);
    const QPointer<QWidget> target(parent);
    m_diskKeyStore->storeKey(keyId, password, [self, target, vmName, done = std::move(done)](bool ok) {
        if (!self)
            return;
        if (!ok)
            KMessageBox::error(target ? target.data() : self.data(),
                               i18n("The password of '%1' could not be stored in KWallet. "
                                    "KEMU asks for it the next time the virtual machine starts.",
                                    vmName),
                               i18nc("@title:window", "KWallet"));
        if (done)
            done(ok);
    });
}

void MainWindow::storeDiskPassword(const QString &vmName, EditVmDialog *dialog, QWidget *parent)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !entry->config.isEncrypted())
        return;

    const QString keyId = entry->config.diskKeyId();
    const QPointer<DiskPasswordDialog> prompt = new DiskPasswordDialog(entry->config.diskPaths(getVmDir(vmName)).value(0), false, parent);
    prompt->setPrompt(i18n("Enter the password of the system disk of '%1' to store it in KWallet.", vmName));
    const bool accepted = prompt->exec() == QDialog::Accepted;
    if (!prompt)
        return;
    const QString password = prompt->password();
    delete prompt;
    if (!accepted)
        return;

    const QPointer<EditVmDialog> target(dialog);
    storeDiskKeyInWallet(vmName, keyId, password, parent, [this, target](bool) {
        if (target)
            target->refreshEncryptionState();
        updateDetails();
    });
}

void MainWindow::forgetDiskPassword(const QString &vmName, EditVmDialog *dialog, QWidget *parent)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !entry->config.isEncrypted())
        return;
    const QString keyId = entry->config.diskKeyId();

    const auto answer = KMessageBox::warningContinueCancel(parent,
                                                           i18n("Remove the password of '%1' from KWallet?\n\n"
                                                                "KEMU then asks for it whenever the virtual machine starts. If you forget it, "
                                                                "the content of the disks is lost.",
                                                                vmName),
                                                           i18nc("@title:window", "Remove Password"),
                                                           KGuiItem(i18n("Remove"), u"edit-delete"_s));
    if (answer != KMessageBox::Continue)
        return;

    const QPointer<EditVmDialog> target(dialog);
    m_diskKeyStore->removeKey(keyId, [this, target](bool) {
        if (target)
            target->refreshEncryptionState();
        updateDetails();
    });
}

void MainWindow::encryptSystemDisk(const QString &vmName, EditVmDialog *dialog, QWidget *parent)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->config.isEncrypted() || veModel->isBusy(vmName))
        return;

    const QString title = i18nc("@title:window", "Encrypt System Disk");
    if (entry->config.isLinkedClone()) {
        KMessageBox::error(parent, i18n("A linked clone shares its disk with its source and cannot be encrypted. Make it independent first."), title);
        return;
    }
    if (entry->hasSavestateFile) {
        KMessageBox::error(parent,
                           i18n("'%1' has a saved state, which would stay unencrypted. Resume and shut it down, or discard the state first.", vmName),
                           title);
        return;
    }

    if (!requireTpmRekeyTools(vmName, parent))
        return;

    const QDir vmDir = getVmDir(vmName);
    const QStringList diskPaths = entry->config.diskPaths(vmDir);
    const QStringList snapshots = SnapshotManager().snapshotNames(diskPaths);

    QString text = i18n(
        "Encrypt the system disk of '%1'?\n\n"
        "It is copied into an encrypted image, which needs free space of about its current size. The unencrypted original is deleted afterwards. The TPM state "
        "is encrypted as well.\n\n"
        "Additional disks stay unencrypted and Save State is no longer available.",
        vmName);
    if (!snapshots.isEmpty())
        text += u"\n\n"_s + i18np("The snapshot (%2) is deleted.", "All %1 snapshots (%2) are deleted.", snapshots.size(), snapshots.join(u", "_s));
    if (KMessageBox::warningContinueCancel(parent, text, title, KGuiItem(i18n("Continue"), u"lock"_s)) != KMessageBox::Continue)
        return;

    const QPointer<EditVmDialog> target(dialog);
    const QPointer<QWidget> view(parent);
    const QPointer<NewDiskPasswordDialog> prompt = new NewDiskPasswordDialog(parent);
    prompt->setPrompt(i18n("Choose the password that encrypts the system disk of '%1'.", vmName));
    const bool accepted = prompt->exec() == QDialog::Accepted;
    if (!prompt)
        return;
    const QString password = prompt->password();
    const bool store = prompt->storeInWallet();
    delete prompt;
    if (!accepted || !target || veModel->isBusy(vmName))
        return;

    auto *job = new EncryptDiskJob(EncryptDiskJob::Mode::Encrypt, vmName, vmDir, diskPaths.value(0), diskPaths.mid(1), snapshots, password.toUtf8(), this);
    runEncryptionJob(job, target, view, [this, vmName, target, view, password, store] {
        const QString vmPath = getVmDir(vmName).absolutePath();
        VMConfig config = loadVmConfig(vmPath);
        config.setDiskKeyId(QUuid::createUuid().toString(QUuid::WithoutBraces));
        if (config.exitAction() == VMSpecs::ExitAction::SaveState)
            config.setExitAction(VMSpecs::ExitAction::Shutdown);
        saveVmConfig(vmPath, config);
        veModel->updateConfig(vmName, config);
        if (currentConfig.name() == vmName)
            currentConfig = config;
        if (store)
            storeDiskKeyInWallet(vmName, config.diskKeyId(), password, view ? view.data() : target.data(), [this, target](bool) {
                if (target)
                    target->refreshEncryptionState();
                updateDetails();
            });
        if (target)
            target->setDiskKeyId(config.diskKeyId());
        statusBar()->showMessage(i18n("The system disk of '%1' is encrypted.", vmName));
    });
}

void MainWindow::decryptSystemDisk(const QString &vmName, EditVmDialog *dialog, QWidget *parent)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !entry->config.isEncrypted() || veModel->isBusy(vmName))
        return;
    if (!requireTpmRekeyTools(vmName, parent))
        return;

    const QDir vmDir = getVmDir(vmName);
    const QStringList diskPaths = entry->config.diskPaths(vmDir);
    const QStringList snapshots = SnapshotManager().snapshotNames(diskPaths);
    const QString keyId = entry->config.diskKeyId();

    QString text = i18n(
        "Decrypt the system disk of '%1'?\n\n"
        "It is copied into an unencrypted image, which needs free space of about its current size. The TPM state is decrypted as well, "
        "and the password is removed from KWallet.",
        vmName);
    if (!snapshots.isEmpty())
        text += u"\n\n"_s + i18np("The snapshot (%2) is deleted.", "All %1 snapshots (%2) are deleted.", snapshots.size(), snapshots.join(u", "_s));
    if (KMessageBox::warningContinueCancel(parent, text, i18nc("@title:window", "Decrypt System Disk"), KGuiItem(i18n("Continue"), u"unlock"_s))
        != KMessageBox::Continue)
        return;

    const QPointer<EditVmDialog> target(dialog);
    const QPointer<QWidget> view(parent);
    requestDiskKey(
        vmName,
        i18n("Enter the password of the system disk of '%1' to decrypt it.", vmName),
        [this, vmName, vmDir, diskPaths, snapshots, target, view, keyId](std::optional<QByteArray> key) {
            if (!key || !target || veModel->isBusy(vmName))
                return;

            auto *job = new EncryptDiskJob(EncryptDiskJob::Mode::Decrypt, vmName, vmDir, diskPaths.value(0), diskPaths.mid(1), snapshots, *key, this);
            runEncryptionJob(job, target, view, [this, vmName, target, keyId] {
                const QString vmPath = getVmDir(vmName).absolutePath();
                VMConfig config = loadVmConfig(vmPath);
                config.setDiskKeyId({});
                saveVmConfig(vmPath, config);
                veModel->updateConfig(vmName, config);
                if (currentConfig.name() == vmName)
                    currentConfig = config;
                m_diskKeyStore->removeKey(keyId, [this](bool) {
                    updateDetails();
                });
                if (target)
                    target->setDiskKeyId({});
                statusBar()->showMessage(i18n("The system disk of '%1' is decrypted.", vmName));
            });
        },
        false);
}

void MainWindow::runEncryptionJob(EncryptDiskJob *job, EditVmDialog *dialog, QWidget *parent, std::function<void()> succeeded)
{
    const bool encrypt = job->mode() == EncryptDiskJob::Mode::Encrypt;
    const QString vmName = job->vmName();
    const QString title = encrypt ? i18nc("@title:window", "Encrypt System Disk") : i18nc("@title:window", "Decrypt System Disk");
    const QPointer<QWidget> target(parent ? parent : dialog);

    if (jobTracker)
        jobTracker->registerJob(job);
    veModel->setVmState(vmName, encrypt ? VmEntry::State::Encrypting : VmEntry::State::Decrypting);

    // Modal over the dialog that asked, so nothing else touches the VM meanwhile.
    auto *progress = new QProgressDialog(encrypt ? i18n("Encrypting the system disk of '%1'…", vmName) : i18n("Decrypting the system disk of '%1'…", vmName),
                                         i18n("Cancel"),
                                         0,
                                         1000,
                                         target);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    connect(job, &KJob::percentChanged, progress, [progress](KJob *, unsigned long percent) {
        progress->setValue(int(percent) * 10);
    });
    connect(progress, &QProgressDialog::canceled, job, [job] {
        job->kill(KJob::EmitResult);
    });
    progress->show();

    connect(job, &KJob::result, this, [this, vmName, title, target, progress, succeeded = std::move(succeeded)](KJob *kjob) {
        auto *cryptJob = qobject_cast<EncryptDiskJob *>(kjob);
        progress->disconnect();
        progress->close();
        veModel->setVmState(vmName, VmEntry::State::Stopped);

        if (kjob->error() == KJob::KilledJobError) {
            statusBar()->showMessage(i18n("Operation cancelled."));
        } else if (kjob->error()) {
            KMessageBox::error(target, kjob->errorText(), title);
        } else {
            succeeded();
            if (cryptJob && !cryptJob->warnings().isEmpty())
                KMessageBox::information(target, cryptJob->warnings().join(u'\n'), title);
        }

        if (currentConfig.name() == vmName)
            updateDetails();
        updateActionStates();
    });

    job->start();
}

void MainWindow::changeDiskPassword(const QString &vmName, EditVmDialog *dialog, QWidget *parent)
{
    if (!requireTpmRekeyTools(vmName, parent))
        return;
    const QPointer<EditVmDialog> target(dialog);
    const QPointer<QWidget> view(parent);

    const QString question = i18n("Enter the current password of the system disk of '%1'.", vmName);
    requestDiskKey(vmName, question, [this, vmName, target, view](std::optional<QByteArray> oldKey) {
        const VmEntry *entry = veModel->entryByName(vmName);
        if (!oldKey || !target || !entry || veModel->isBusy(vmName))
            return;
        const QString keyId = entry->config.diskKeyId();
        const QString systemDisk = entry->config.diskPaths(getVmDir(vmName)).value(0);

        // The disk properties may be closed meanwhile, the edit dialog stays.
        QWidget *const asking = view ? view.data() : target.data();
        const QPointer<KNewPasswordDialog> prompt = new KNewPasswordDialog(asking);
        prompt->setWindowTitle(i18nc("@title:window", "Change Disk Password"));
        prompt->setPrompt(i18n("Enter the new password for the system disk of '%1'.", vmName));
        prompt->setMinimumPasswordLength(8);
        const bool accepted = prompt->exec() == QDialog::Accepted;
        if (!prompt || !target)
            return;
        const QString newPassword = prompt->password();
        delete prompt;
        if (!accepted)
            return;

        const bool wasStored = DiskKeyStore::hasKey(keyId);
        auto *job = new DiskPasswordJob(vmName, {systemDisk}, *oldKey, newPassword.toUtf8(), this);
        job->setTpmStateDir(getVmDir(vmName).absolutePath());

        // Modal over the dialog that asked, so the VM cannot start meanwhile.
        auto *progress = new QProgressDialog(i18n("Changing the password of the system disk…"), {}, 0, 0, asking);
        progress->setWindowModality(Qt::WindowModal);
        progress->setMinimumDuration(0);
        progress->setAttribute(Qt::WA_DeleteOnClose);
        progress->show();

        const QPointer<QWidget> messageParent(asking);
        connect(job, &KJob::result, this, [this, vmName, target, messageParent, progress, keyId, wasStored, newPassword](KJob *kjob) {
            progress->close();
            if (kjob->error()) {
                KMessageBox::error(messageParent, kjob->errorText(), i18nc("@title:window", "Change Disk Password"));
                return;
            }
            if (wasStored) {
                storeDiskKeyInWallet(vmName, keyId, newPassword, messageParent, [target](bool) {
                    if (target)
                        target->refreshEncryptionState();
                });
            }
            statusBar()->showMessage(i18n("The disk password was changed."));
        });
        job->start();
    });
}

QString MainWindow::linkBlockReason(const VmEntry *entry) const
{
    if (!entry)
        return {};

    if (entry->isFrozen()) {
        return i18np("'%2' is frozen: the linked clone %3 is based on its disks. Delete it or make it independent first.",
                     "'%2' is frozen: the linked clones %3 are based on its disks. Delete them or make them independent first.",
                     entry->linkedClones.size(),
                     entry->name,
                     entry->linkedClones.join(u", "_s));
    }

    if (entry->linkedSourceMissing)
        return i18n("'%1' is a linked clone of '%2', which is missing. It cannot run without the disks of its source.",
                    entry->name,
                    entry->config.linkedSourceName());

    return {};
}

QString MainWindow::discardBlockReason(const VmEntry *entry) const
{
    if (!entry)
        return {};

    // QEMU cannot make an encrypted overlay.
    if (entry->config.isEncrypted())
        return i18n("'%1' has an encrypted system disk; its changes cannot be discarded.", entry->name);

    // Resuming would consume the state, though the run discards its changes.
    if (entry->hasSavestateFile)
        return i18n("'%1' has a saved state. Resume it, or discard the saved state, first.", entry->name);

    const VMConfig::DeployState deployState = entry->config.deployState();
    if (deployState != VMConfig::DeployState::None && deployState != VMConfig::DeployState::Complete)
        return i18n("'%1' has not finished its deployment yet.", entry->name);

    return {};
}

QString MainWindow::linkedCloneBlockReason(const VmEntry *entry) const
{
    if (!entry)
        return {};

    // The overlay would have to be encrypted too, and QEMU would need the
    // key for the source's disk as well.
    if (entry->config.isEncrypted())
        return i18n("'%1' has an encrypted system disk and can only be cloned in full.", entry->name);

    // One level only: a chain would freeze VMs that are clones themselves.
    if (entry->config.isLinkedClone())
        return i18n("'%1' is a linked clone itself and can only be cloned in full.", entry->name);

    if (entry->hasSavestateFile)
        return i18n("A linked clone needs a source that was shut down. Discard the saved state of '%1' or resume and shut it down first.", entry->name);

    const VMConfig::DeployState deployState = entry->config.deployState();
    if (deployState != VMConfig::DeployState::None && deployState != VMConfig::DeployState::Complete)
        return i18n("'%1' has not finished its deployment yet.", entry->name);

    if (entry->config.diskPath().isEmpty())
        return i18n("'%1' has no disk to share.", entry->name);

    return {};
}

void MainWindow::changeISO()
{
    if (!currentConfig.name().isEmpty())
        changeISOForVm(currentConfig.name());
}

void MainWindow::ejectISO()
{
    if (!currentConfig.name().isEmpty())
        ejectISOForVm(currentConfig.name());
}

void MainWindow::insertAgentMedium()
{
    if (!currentConfig.name().isEmpty())
        insertAgentMediumForVm(currentConfig.name());
}

void MainWindow::changeFloppy()
{
    if (!currentConfig.name().isEmpty())
        changeFloppyForVm(currentConfig.name());
}

void MainWindow::ejectFloppy()
{
    if (!currentConfig.name().isEmpty())
        ejectFloppyForVm(currentConfig.name());
}

bool MainWindow::changeISOForVm(const QString &vmName, const QString &imagePath)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->isFrozen())
        return false;

    QString isoPath = imagePath;
    if (isoPath.isEmpty()) {
        const QDir startDir = m_lastMediaDir.value(vmName, QDir::homePath());
        isoPath = openFileFor(vmName, i18n("Select ISO Image"), startDir.absolutePath(), i18n("ISO Files (*.iso)"));
    }
    if (isoPath.isEmpty())
        return false;
    entry = veModel->entryByName(vmName); // the dialog ran an event loop
    if (!entry || entry->isFrozen())
        return false;

    // KEMU's own kemu-agent medium does not move the file dialog to its folder.
    if (isoPath != GuestAgentMedium::defaultMediumPath())
        m_lastMediaDir[vmName] = QFileInfo(isoPath).absolutePath();

    if (veModel->isRunning(vmName)) {
        if (!entry->qmpClient || !entry->qmpClient->isConnected()) {
            KMessageBox::error(dialogParentFor(vmName), monitorNotReadyText(vmName));
            return false;
        }

        const QMPResult result =
            entry->qmpClient->sendCommandSync(u"blockdev-change-medium"_s, {{u"id"_s, u"cdrom0"_s}, {u"filename"_s, isoPath}, {u"format"_s, u"raw"_s}});

        if (!result.success) {
            if (isTrayLockedByGuest(result.errorMessage)) {
                KMessageBox::information(dialogParentFor(vmName),
                                         i18n("The guest has locked the CD/DVD drive, usually because the disc is mounted. KEMU has asked the "
                                              "guest to eject it. Once the disc is out, insert the new image again."),
                                         i18n("Changing ISO Failed"));
                return false;
            }
            KMessageBox::error(dialogParentFor(vmName), result.errorMessage, i18n("Changing ISO Failed"));
            return false;
        }
        statusBar()->showMessage(i18n("ISO changed successfully."));
        entry = veModel->entryByName(vmName); // so did sendCommandSync()
        if (!entry)
            return false;
    }

    // Base on currentConfig for the selected VM to preserve existing behaviour,
    // otherwise take the model's stored config.
    VMConfig cfg = (vmName == currentConfig.name()) ? currentConfig : entry->config;
    cfg.setISOPath(isoPath);
    veModel->updateConfig(vmName, cfg);
    saveVmConfig(getVmDir(vmName).absolutePath(), cfg);

    if (vmName == currentConfig.name()) {
        currentConfig = cfg;
        updateActionStates();
        updateDetails();
    }
    pushMediaStateToViewer(vmName);
    return true;
}

void MainWindow::insertAgentMediumForVm(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->isFrozen())
        return;

    const QString title = i18nc("@title:window", "kemu-agent CD Image");

    if (const QString blocker = agentMediumBlocker(entry->config); !blocker.isEmpty()) {
        KMessageBox::information(dialogParentFor(vmName), blocker, title);
        return;
    }
    const QString architecture = guestArchitectureName(entry->config.architecture());

    // The bundle the user chose before, then those installed with KEMU
    // (share/kemu/agent); for each architecture the newest one counts.
    KConfigGroup group = KSharedConfig::openConfig(u"kemurc"_s)->group(u"GuestAgent"_s);
    const QString chosen = group.readEntry("Bundle", QString());
    QStringList paths;
    if (QFileInfo::exists(chosen)) {
        paths << chosen;
    } else if (!chosen.isEmpty()) {
        group.deleteEntry("Bundle");
        Utils::syncConfig(group);
    }
    paths << GuestAgentMedium::installedBundlePaths();
    QList<GuestAgentMedium::Bundle> bundles = GuestAgentMedium::findBundles(paths);

    const auto bundleFor = [&architecture](const QList<GuestAgentMedium::Bundle> &list) -> std::optional<GuestAgentMedium::Bundle> {
        for (const GuestAgentMedium::Bundle &bundle : GuestAgentMedium::newestPerArchitecture(list)) {
            if (bundle.architecture == architecture)
                return bundle;
        }
        return std::nullopt;
    };

    // None for this guest: say where bundles come from, and offer to pick one.
    while (!bundleFor(bundles)) {
        QStringList available;
        for (const GuestAgentMedium::Bundle &bundle : GuestAgentMedium::newestPerArchitecture(bundles))
            available << bundle.architecture;
        const QString pattern = u"kemu-agent-<version>-linux-%1.tar.gz"_s.arg(architecture);
        const QString text = available.isEmpty() ? xi18nc("@info",
                                                          "<para>KEMU makes the kemu-agent CD image from a kemu-agent bundle, and none is installed.</para>"
                                                          "<para>Bundles are built from KEMU's sources with <command>cmake -S agent/packaging/bundle</command> "
                                                          "and installed to <filename>share/kemu/agent</filename> (see KEMU's README, "
                                                          "\"Build, install, uninstall\"). You can also choose a bundle "
                                                          "(<filename>%1</filename>) yourself.</para>",
                                                          pattern)
                                                 : xi18nc("@info %2 lists architectures",
                                                          "<para>There is no kemu-agent bundle for %1 guests, only for %2.</para>"
                                                          "<para>Choose a bundle for %1 (<filename>%3</filename>)?</para>",
                                                          architecture,
                                                          available.join(i18nc("@info separator of a list", ", ")),
                                                          pattern);
        if (KMessageBox::questionTwoActions(dialogParentFor(vmName),
                                            text,
                                            title,
                                            KGuiItem(i18n("Choose Bundle…"), u"document-open"_s),
                                            KStandardGuiItem::cancel())
            != KMessageBox::PrimaryAction)
            return;

        const QString file = openFileFor(vmName,
                                         i18nc("@title:window", "Choose a kemu-agent Bundle"),
                                         chosen.isEmpty() ? QDir::homePath() : QFileInfo(chosen).absolutePath(),
                                         i18n("kemu-agent bundles (kemu-agent-*.tar.gz kemu-agent-*.tar.xz BUNDLE-INFO)"));
        if (file.isEmpty())
            return;
        QString error;
        const std::optional<GuestAgentMedium::Bundle> bundle = GuestAgentMedium::readBundle(file, &error);
        if (!bundle) {
            KMessageBox::error(dialogParentFor(vmName), error, title);
            continue;
        }
        if (bundle->architecture != architecture) {
            KMessageBox::error(dialogParentFor(vmName), i18n("This bundle is for %1 guests, not for %2 guests.", bundle->architecture, architecture), title);
            continue;
        }
        group.writeEntry("Bundle", file);
        Utils::syncConfig(group);
        bundles.prepend(*bundle);
    }
    const QString mediumVersion = bundleFor(bundles)->version;

    // The dialogs ran an event loop: the VM may be gone or busy by now.
    entry = veModel->entryByName(vmName);
    if (!entry || entry->isFrozen())
        return;

    // A disc the user inserted is replaced only when they agree.
    const QString isoPath = GuestAgentMedium::defaultMediumPath();
    const QString inserted = entry->config.isoPath();
    if (!inserted.isEmpty() && QFileInfo(inserted).absoluteFilePath() != QFileInfo(isoPath).absoluteFilePath()) {
        const QString question = i18n("The CD drive holds %1. Replace it with the kemu-agent CD image?", QFileInfo(inserted).fileName());
        if (KMessageBox::questionTwoActions(dialogParentFor(vmName), question, title, KGuiItem(i18n("Replace"), u"media-optical"_s), KStandardGuiItem::cancel())
            != KMessageBox::PrimaryAction)
            return;
    }

    QString error;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool built = GuestAgentMedium::build(bundles, isoPath, error);
    QApplication::restoreOverrideCursor();
    if (!built) {
        KMessageBox::error(dialogParentFor(vmName), i18n("Could not make the kemu-agent CD image: %1", error), title);
        return;
    }

    const bool running = veModel->isRunning(vmName);
    if (!changeISOForVm(vmName, isoPath))
        return;
    if (!running) {
        statusBar()->showMessage(i18n("The kemu-agent CD image is inserted for the next start of '%1'.", vmName));
        return;
    }
    statusBar()->showMessage(i18n("kemu-agent CD image inserted in '%1'.", vmName));

    // How to go on in the guest, and what the guest runs now, if it says.
    QString guestVersion;
    const VmRuntimeInfo *rt = m_runtimeManager ? m_runtimeManager->runtime(vmName) : nullptr;
    const KemuAgentClient *agent = rt ? rt->kemuAgent.data() : nullptr;
    if (agent && agent->status() == KemuAgentClient::Status::Connected)
        guestVersion = agent->agentInfo().version;

    // Not modal: the command is typed in the guest while the dialog shows it.
    // A dialog from an earlier insert into this VM makes way for the new one.
    const QString dialogName = u"AgentMediumDialog:%1"_s.arg(vmName);
    QWidget *parent = dialogParentFor(vmName);
    if (auto *previous = parent->findChild<AgentMediumDialog *>(dialogName, Qt::FindDirectChildrenOnly))
        previous->close();
    auto *dialog = new AgentMediumDialog(vmName, mediumVersion, guestVersion, parent);
    dialog->setObjectName(dialogName);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::ejectISOForVm(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->isFrozen())
        return;

    if (veModel->isRunning(vmName)) {
        if (!entry->qmpClient || !entry->qmpClient->isConnected()) {
            KMessageBox::error(dialogParentFor(vmName), monitorNotReadyText(vmName));
            return;
        }

        QJsonObject ejectArgs;
        ejectArgs.insert(u"id"_s, u"cdrom0"_s);
        const QMPResult result = entry->qmpClient->sendCommandSync(u"eject"_s, ejectArgs);

        if (!result.success) {
            if (isTrayLockedByGuest(result.errorMessage)) {
                // Not an error yet: the tray opens once the guest lets go.
                KMessageBox::information(dialogParentFor(vmName),
                                         i18n("The guest has locked the CD/DVD drive, usually because the disc is mounted. KEMU has asked the "
                                              "guest to eject it, which Linux guests usually do right away. Otherwise, unmount or eject "
                                              "the disc in the guest."),
                                         i18n("Eject"));
                return;
            }
            KMessageBox::error(dialogParentFor(vmName), result.errorMessage, i18n("Eject Failed"));
            return;
        }
        statusBar()->showMessage(i18n("ISO ejected."));
        entry = veModel->entryByName(vmName); // sendCommandSync() ran an event loop
        if (!entry)
            return;
    }

    VMConfig cfg = (vmName == currentConfig.name()) ? currentConfig : entry->config;
    cfg.clearISOPath();
    cfg.setBootFromIso(false);
    veModel->updateConfig(vmName, cfg);
    saveVmConfig(getVmDir(vmName).absolutePath(), cfg);

    if (vmName == currentConfig.name()) {
        currentConfig = cfg;
        updateActionStates();
        updateDetails();
    }
    pushMediaStateToViewer(vmName);
}

void MainWindow::changeFloppyForVm(const QString &vmName, const QString &droppedPath)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->isFrozen())
        return;

    QString imagePath = droppedPath;
    if (imagePath.isEmpty()) {
        const QDir startDir = m_lastMediaDir.value(vmName, QDir::homePath());
        imagePath = openFileFor(vmName, i18n("Select Floppy Image"), startDir.absolutePath(), i18n("Floppy Images (*.img *.ima *.flp *.vfd);;All Files (*)"));
    }
    if (imagePath.isEmpty())
        return;
    entry = veModel->entryByName(vmName); // the dialog ran an event loop
    if (!entry || entry->isFrozen())
        return;

    m_lastMediaDir[vmName] = QFileInfo(imagePath).absolutePath();

    if (veModel->isRunning(vmName)) {
        if (!entry->qmpClient || !entry->qmpClient->isConnected()) {
            KMessageBox::error(dialogParentFor(vmName), monitorNotReadyText(vmName));
            return;
        }

        QJsonObject args{{u"id"_s, u"fda"_s}, {u"filename"_s, imagePath}, {u"format"_s, u"raw"_s}};
        // A run that discards its changes writes to no image of the host.
        if (entry->discardsChanges)
            args.insert(u"read-only-mode"_s, u"read-only"_s);
        const QMPResult result = entry->qmpClient->sendCommandSync(u"blockdev-change-medium"_s, args);

        if (!result.success) {
            KMessageBox::error(dialogParentFor(vmName), result.errorMessage, i18n("Changing floppy image failed"));
            return;
        }
        statusBar()->showMessage(i18n("Floppy image changed successfully."));
        entry = veModel->entryByName(vmName); // so did sendCommandSync()
        if (!entry)
            return;
    }

    VMConfig cfg = (vmName == currentConfig.name()) ? currentConfig : entry->config;
    cfg.setFloppyPath(imagePath);
    cfg.setBootFromFloppy(false);
    veModel->updateConfig(vmName, cfg);
    saveVmConfig(getVmDir(vmName).absolutePath(), cfg);

    if (vmName == currentConfig.name()) {
        currentConfig = cfg;
        updateActionStates();
        updateDetails();
    }
    pushMediaStateToViewer(vmName);
}

void MainWindow::ejectFloppyForVm(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->isFrozen())
        return;

    if (veModel->isRunning(vmName)) {
        if (!entry->qmpClient || !entry->qmpClient->isConnected()) {
            KMessageBox::error(dialogParentFor(vmName), monitorNotReadyText(vmName));
            return;
        }

        QJsonObject ejectArgs;
        ejectArgs.insert(u"id"_s, u"fda"_s);
        const QMPResult result = entry->qmpClient->sendCommandSync(u"eject"_s, ejectArgs);

        if (!result.success) {
            KMessageBox::error(dialogParentFor(vmName), result.errorMessage, i18n("Eject floppy failed"));
            return;
        }
        statusBar()->showMessage(i18n("Floppy ejected."));
        entry = veModel->entryByName(vmName); // sendCommandSync() ran an event loop
        if (!entry)
            return;
    }

    VMConfig cfg = (vmName == currentConfig.name()) ? currentConfig : entry->config;
    cfg.clearFloppyPath();
    veModel->updateConfig(vmName, cfg);
    saveVmConfig(getVmDir(vmName).absolutePath(), cfg);

    if (vmName == currentConfig.name()) {
        currentConfig = cfg;
        updateActionStates();
        updateDetails();
    }
    pushMediaStateToViewer(vmName);
}

void MainWindow::pushMediaStateToViewer(const QString &vmName)
{
    auto *win = m_runtimeManager->viewerWindow(vmName);
    if (!win)
        return;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry)
        return;

    const QString isoPath = entry->config.isoPath();
    const QString floppyPath = entry->config.floppyPath();

    win->setMediaState(!isoPath.isEmpty(),
                       isoPath.isEmpty() ? QString() : QFileInfo(isoPath).fileName(),
                       !floppyPath.isEmpty(),
                       floppyPath.isEmpty() ? QString() : QFileInfo(floppyPath).fileName());
}

void MainWindow::pushGuestAgentStateToViewer(const QString &vmName)
{
    auto *win = m_runtimeManager->viewerWindow(vmName);
    if (!win)
        return;

    GuestAgentView view;
    const VmRuntimeInfo *rt = m_runtimeManager->runtime(vmName);
    if (const GuestAgentClient *agent = rt ? rt->guestAgent.data() : nullptr) {
        switch (agent->status()) {
        case GuestAgentClient::Status::Waiting:
            view.state = GuestAgentView::State::Waiting;
            break;
        case GuestAgentClient::Status::Syncing:
            view.state = GuestAgentView::State::Connecting;
            break;
        case GuestAgentClient::Status::Connected:
            view.state = GuestAgentView::State::Connected;
            break;
        case GuestAgentClient::Status::Unresponsive:
            view.state = GuestAgentView::State::Unresponsive;
            break;
        }
        if (agent->isConnected()) {
            const GuestAgentClient::GuestInfo info = agent->guestInfo();
            view.version = agent->version();
            view.hostName = info.hostName;
            view.osName = info.osName;
            view.addresses = info.addresses;
        }
    }
    win->setGuestAgentState(view);
}

void MainWindow::pushGraphicsStateToViewer(const QString &vmName)
{
    auto *win = m_runtimeManager->viewerWindow(vmName);
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!win || !entry)
        return;

    // What buildArgs() put on the command line; the configuration of a
    // running VM cannot change.
    const VMConfig &cfg = entry->config;
    GraphicsRequest request;
    request.acceleration = QemuCommandBuilder::uses3dAcceleration(cfg);
    request.hostBlobs = QemuCommandBuilder::usesHostBlobs(cfg);
    request.hostmemMb = cfg.gpuHostmemMb();
    request.vulkan = QemuCommandBuilder::usesVenus(cfg);
    request.nativeContext = QemuCommandBuilder::usesNativeContext(cfg);
    win->setGraphicsRequest(request);
}

void MainWindow::pushNetworkStateToViewer(const QString &vmName)
{
    auto *win = m_runtimeManager->viewerWindow(vmName);
    if (!win)
        return;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry)
        return;

    const VMConfig &cfg = entry->config;
    if (cfg.networkCard() == VMSpecs::NetworkCard::None) {
        win->setNetworkState(QString(), false);
        return;
    }

    const QString label = u"%1 (%2)"_s.arg(VMConfig::toUIString(cfg.networkCard()), VMConfig::toUIString(cfg.networkMode()));
    win->setNetworkState(label, loadViewerPrefs(vmName).networkLinkUp);
}

void MainWindow::shrinkDisk()
{
    if (currentConfig.name().isEmpty())
        return;
    compactDisk(currentConfig.name(), currentConfig.diskPaths(getVmDir(currentConfig.name())).value(0), this);
}

void MainWindow::freeUnusedBlocks()
{
    const QString vmName = currentConfig.name();
    const VmRuntimeInfo *rt = vmName.isEmpty() ? nullptr : m_runtimeManager->runtime(vmName);
    GuestAgentClient *agent = rt ? rt->guestAgent.data() : nullptr;
    if (!agent || !agent->isConnected() || m_freeingBlocks.contains(vmName))
        return;

    // Measured on the host: what the guest reports is vague or missing.
    const QStringList diskPaths = currentConfig.diskPaths(getVmDir(vmName));
    const auto allocatedBytes = [diskPaths] {
        qint64 total = 0;
        for (const QString &path : diskPaths)
            total += QemuImgProcess::inspect(path).actualSizeBytes;
        return total;
    };
    const qint64 before = allocatedBytes();

    m_freeingBlocks.insert(vmName);
    updateActionStates();
    statusBar()->showMessage(i18n("Freeing unused blocks in '%1'…", vmName));

    // Large file systems take a while.
    constexpr int kTrimTimeoutMs = 30 * 60 * 1000;
    const QPointer<MainWindow> self(this);
    agent->sendCommand(
        u"guest-fstrim"_s,
        {},
        [self, vmName, before, allocatedBytes](bool ok, const QJsonValue &result, const QString &error) {
            if (!self)
                return;
            self->m_freeingBlocks.remove(vmName);
            self->updateActionStates();

            if (!ok) {
                self->statusBar()->showMessage(i18n("Freeing unused blocks in '%1' failed: %2", vmName, error));
                self->notifyEvent(u"unusedBlocksFreed"_s, vmName, i18n("Freeing unused blocks failed: %1", error));
                return;
            }

            // Per file system; one that cannot be trimmed is no reason to fail.
            QStringList failed;
            const QJsonArray paths = result.toObject().value(u"paths"_s).toArray();
            for (const QJsonValue &path : paths) {
                const QJsonObject entry = path.toObject();
                if (entry.contains(u"error"_s))
                    failed << entry.value(u"path"_s).toString();
            }

            const qint64 freed = qMax<qint64>(0, before - allocatedBytes());
            QString message = i18n("Freed %1 in the disk images of '%2'.", KFormat().formatByteSize(freed), vmName);
            if (!failed.isEmpty())
                message += u' ' + i18np("%2 could not be trimmed.", "%2 could not be trimmed.", failed.size(), failed.join(u", "_s));
            self->statusBar()->showMessage(message);
            self->notifyEvent(u"unusedBlocksFreed"_s, vmName, message);
            if (self->currentConfig.name() == vmName)
                self->updateDetails();
        },
        kTrimTimeoutMs);
}

void MainWindow::compactDisk(const QString &vmName, const QString &diskPath, QWidget *parent)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || diskPath.isEmpty() || veModel->isBusy(vmName))
        return;

    const QString title = i18nc("@title:window", "Compact Disk Image");
    if (const QString blocker = linkBlockReason(entry); !blocker.isEmpty()) {
        KMessageBox::error(parent, blocker, title);
        return;
    }

    const VMConfig config = entry->config;
    const QStringList diskPaths = config.diskPaths(getVmDir(vmName));
    const QString systemDisk = diskPaths.value(0);
    const bool isSystemDisk = diskPath == systemDisk;
    QStringList otherDisks = diskPaths;
    otherDisks.removeAll(diskPath);

    QString sizeInfo;
    if (const QemuImgProcess::ImageInfo info = diskInfoFor(diskPath); info.isValid) {
        sizeInfo = i18n("\n\nCurrent size: %1 GB (virtual), %2 GB (actual on disk)",
                        QString::number(info.virtualSizeGb(), 'f', 1),
                        QString::number(info.actualSizeGb(), 'f', 1));
    }

    QString diskName = QFileInfo(diskPath).fileName();
    for (const DiskConfig &disk : config.extraDisks()) {
        if (disk.fileName == diskName && !disk.label.isEmpty())
            diskName = disk.label;
    }

    const QString question = isSystemDisk ? i18n(
                                                "Compact the system disk of VM '%1'?\n\n"
                                                "This rewrites the disk image to reclaim unused space. "
                                                "The VM must remain stopped during the operation.%2",
                                                vmName,
                                                sizeInfo)
                                          : i18n(
                                                "Compact the disk '%2' of VM '%1'?\n\n"
                                                "This rewrites the disk image to reclaim unused space. "
                                                "The VM must remain stopped during the operation.%3",
                                                vmName,
                                                diskName,
                                                sizeInfo);

    // qemu-img convert writes the current state only. A snapshot spans all
    // disks, so it is deleted from the others as well.
    const QStringList snapshots = SnapshotManager().snapshotNames(diskPaths);

    KMessageBox::ButtonCode answer;
    if (snapshots.isEmpty()) {
        answer = KMessageBox::questionTwoActions(parent, question, title, KGuiItem(i18n("Compact"), u"edit-clear-history"_s), KStandardGuiItem::cancel());
    } else {
        const QString warning = i18np("The VM has a snapshot (%2). Compacting deletes it, and the VM can no longer be reverted to it.",
                                      "The VM has %1 snapshots (%2). Compacting deletes all of them, and the VM can no longer be reverted to any of them.",
                                      snapshots.size(),
                                      snapshots.join(u", "_s));
        // Dangerous by default: Cancel is the default button.
        answer =
            KMessageBox::warningTwoActions(parent,
                                           question + u"\n\n"_s + warning,
                                           title,
                                           KGuiItem(i18np("Compact and Delete Snapshot", "Compact and Delete Snapshots", snapshots.size()), u"edit-delete"_s),
                                           KStandardGuiItem::cancel());
    }
    if (answer != KMessageBox::PrimaryAction || veModel->isBusy(vmName))
        return;

    const QPointer<QWidget> target(parent);
    const auto run = [this, vmName, diskPath, otherDisks, snapshots, systemDisk, target](const QByteArray &key) {
        if (veModel->isBusy(vmName))
            return;
        auto *job = new ShrinkJob(vmName, {diskPath}, this);
        if (!key.isEmpty())
            job->setDiskKey(systemDisk, key);
        job->setSnapshotCleanup(otherDisks, snapshots);
        runCompactJob(job, target ? target.data() : this);
    };

    // The encrypted system disk is opened to rewrite it, or to delete its
    // snapshots.
    const bool needsKey = config.isEncrypted() && (isSystemDisk || !SnapshotManager().snapshotNames({systemDisk}).isEmpty());
    if (!needsKey) {
        run({});
        return;
    }
    requestDiskKey(vmName, i18n("Enter the password of the system disk of '%1' to compact it.", vmName), [run](std::optional<QByteArray> key) {
        if (key)
            run(*key);
    });
}

void MainWindow::expandDisk(const QString &vmName, const QString &diskPath, int sizeGb, EditVmDialog *dialog, QWidget *parent)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || diskPath.isEmpty() || veModel->isBusy(vmName))
        return;

    const QString title = i18nc("@title:window", "Expand Disk Image");
    const QemuImgProcess::ImageInfo info = QemuImgProcess::inspect(diskPath);
    const qint64 newBytes = qint64(sizeGb) << 30;
    if (!info.isValid || newBytes <= info.virtualSizeBytes)
        return;

    const VMConfig config = entry->config;
    const QStringList diskPaths = config.diskPaths(getVmDir(vmName));
    const bool isSystemDisk = diskPath == diskPaths.value(0);

    QString diskName = QFileInfo(diskPath).fileName();
    for (const DiskConfig &disk : config.extraDisks()) {
        if (disk.fileName == diskName && !disk.label.isEmpty())
            diskName = disk.label;
    }

    const QString from = QString::number(info.virtualSizeGb(), 'f', 1);
    QString question = isSystemDisk ? i18n("Expand the system disk of '%1' from %2 GB to %3 GB?", vmName, from, sizeGb)
                                    : i18n("Expand the disk '%2' of '%1' from %3 GB to %4 GB?", vmName, diskName, from, sizeGb);
    question += u"\n\n"_s
        + i18n("The disk image cannot be made smaller again. The partition and file system inside are enlarged by the guest: "
               "cloud images do this at the next start, otherwise use the partitioning tool of the guest.");
    if (!SnapshotManager().snapshotNames(diskPaths).isEmpty())
        question += u"\n\n"_s + i18n("Snapshots are kept. Reverting to one of them restores the size the disk had then.");
    if (KMessageBox::questionTwoActions(parent, question, title, KGuiItem(i18n("Expand"), u"zoom-in"_s), KStandardGuiItem::cancel())
        != KMessageBox::PrimaryAction)
        return;

    const QPointer<QWidget> target(parent);
    const QPointer<EditVmDialog> settings(dialog);
    const auto run = [this, vmName, diskPath, sizeGb, newBytes, isSystemDisk, target, settings](const QByteArray &key) {
        if (veModel->isBusy(vmName))
            return;
        auto *job = new ExpandDiskJob(vmName, diskPath, newBytes, this);
        if (!key.isEmpty())
            job->setDiskKey(key);

        // Takes a moment, longer for an encrypted image.
        auto *progress = new QProgressDialog(i18n("Expanding the disk of '%1'…", vmName), {}, 0, 0, target ? target.data() : this);
        progress->setWindowModality(Qt::WindowModal);
        progress->setMinimumDuration(0);
        progress->setAttribute(Qt::WA_DeleteOnClose);
        progress->show();

        connect(job, &KJob::result, this, [this, vmName, diskPath, sizeGb, isSystemDisk, target, settings, progress](KJob *kjob) {
            progress->close();
            QWidget *messageParent = target ? target.data() : this;
            if (kjob->error()) {
                if (!handleWrongDiskPassword(vmName, kjob->errorText().toUtf8()))
                    KMessageBox::error(messageParent, kjob->errorText(), i18nc("@title:window", "Expand Disk Image"));
                return;
            }

            if (isSystemDisk) {
                const QString vmPath = getVmDir(vmName).absolutePath();
                VMConfig config = loadVmConfig(vmPath);
                config.setDiskSizeGb(sizeGb);
                saveVmConfig(vmPath, config);
                veModel->updateConfig(vmName, config);
                if (currentConfig.name() == vmName)
                    currentConfig = config;
            }
            if (settings)
                settings->diskExpanded(diskPath, sizeGb);
            if (currentConfig.name() == vmName)
                updateDetails();
            statusBar()->showMessage(i18n("Disk of VM '%1' expanded to %2 GB.", vmName, sizeGb));
        });
        job->start();
    };

    if (!(config.isEncrypted() && isSystemDisk)) {
        run({});
        return;
    }
    requestDiskKey(vmName, i18n("Enter the password of the system disk of '%1' to expand it.", vmName), [run](std::optional<QByteArray> key) {
        if (key)
            run(*key);
    });
}

void MainWindow::runCompactJob(ShrinkJob *job, QWidget *parent)
{
    const QString vmName = job->vmName();
    if (jobTracker)
        jobTracker->registerJob(job);
    veModel->setVmState(vmName, VmEntry::State::Shrinking);

    // From a dialog: modal over it, so the settings cannot change meanwhile.
    QPointer<QProgressDialog> progress;
    if (parent != this) {
        progress = new QProgressDialog(i18n("Compacting the disk of '%1'…", vmName), i18n("Cancel"), 0, 1000, parent);
        progress->setWindowModality(Qt::WindowModal);
        progress->setMinimumDuration(0);
        progress->setAttribute(Qt::WA_DeleteOnClose);
        connect(job, &KJob::percentChanged, progress, [progress](KJob *, unsigned long percent) {
            progress->setValue(int(percent) * 10);
        });
        connect(progress, &QProgressDialog::canceled, job, [job] {
            job->kill(KJob::EmitResult);
        });
        progress->show();
    }
    const QPointer<QWidget> target(parent);

    connect(job, &ShrinkJob::finished, this, [this, progress, target](KJob *kjob) {
        auto *shrinkJob = qobject_cast<ShrinkJob *>(kjob);
        if (!shrinkJob)
            return;
        if (progress) {
            progress->disconnect();
            progress->close();
        }

        const QString vmName = shrinkJob->vmName();
        veModel->setVmState(vmName, VmEntry::State::Stopped);
        QWidget *messageParent = target ? target.data() : this;

        if (shrinkJob->error() == KJob::KilledJobError) {
            statusBar()->showMessage(i18n("Operation cancelled."));
        } else if (shrinkJob->error()) {
            if (!handleWrongDiskPassword(vmName, shrinkJob->errorText().toUtf8())) {
                statusBar()->showMessage(i18n("Disk compaction of VM '%1' failed: %2", vmName, shrinkJob->errorText()));
                if (messageParent != this)
                    KMessageBox::error(messageParent, shrinkJob->errorText(), i18nc("@title:window", "Compact Disk Image"));
            }
        } else {
            const VMConfig config = loadVmConfig(getVmDir(vmName).absolutePath());

            double actualGb = 0.0;
            bool sizesKnown = true;
            for (const QString &path : config.diskPaths(getVmDir(vmName))) {
                const QemuImgProcess::ImageInfo dInfo = diskInfoFor(path);
                sizesKnown = sizesKnown && dInfo.isValid;
                actualGb += dInfo.actualSizeGb();
            }

            QString newSizeMsg = u"."_s;
            if (sizesKnown) {
                newSizeMsg = i18n(" (now %1 GB).", QString::number(actualGb, 'f', 1));
            }

            statusBar()->showMessage(i18n("Disk of VM '%1' compacted successfully%2", vmName, newSizeMsg));
            if (!shrinkJob->warnings().isEmpty())
                KMessageBox::information(messageParent, shrinkJob->warnings().join(u'\n'), i18nc("@title:window", "Compact Disk Image"));
        }

        if (currentConfig.name() == vmName) {
            updateDetails();
        }
        updateActionStates();

        shrinkJob->deleteLater();
    });

    job->start();

    statusBar()->showMessage(i18n("Compacting disk of VM '%1'…", vmName));
    updateActionStates();
    updateDetails();
}

void MainWindow::manageSnapshots()
{
    manageSnapshotsForVm(selectedVmName());
}

void MainWindow::exportVM()
{
    if (currentConfig.name().isEmpty())
        return;

    if (veModel->isBusy(currentConfig.name())) {
        KMessageBox::error(this, i18n("The VM '%1' is currently busy. Please wait.", currentConfig.name()), i18n("Busy"));
        return;
    }
    QString filterKemu = i18n("KEMU Portable Archives (*.kemu.tar.zst)");
    QString filterOva = i18n("OVA Files (*.ova)");
    QString selectedFilter;

    // The archive keeps the encrypted files as they are; OVA has no
    // encryption and is not offered.
    const bool encrypted = currentConfig.isEncrypted();
    QString filePath = QFileDialog::getSaveFileName(this,
                                                    i18n("Export VM '%1'", currentConfig.name()),
                                                    QDir::homePath() + u"/"_s + currentConfig.name(),
                                                    encrypted ? filterKemu : filterKemu + u";;"_s + filterOva,
                                                    &selectedFilter);

    if (filePath.isEmpty())
        return;

    if (selectedFilter == filterOva) {
        if (!filePath.endsWith(u".ova"_s, Qt::CaseInsensitive))
            filePath += u".ova"_s;
        exportOVA(filePath);
    } else {
        if (!filePath.endsWith(u".kemu.tar.zst"_s))
            filePath += u".kemu.tar.zst"_s;

        auto *job = new ExportJob(currentConfig.name(), getVmDir(currentConfig.name()).absolutePath(), filePath, this);
        if (jobTracker) {
            jobTracker->registerJob(job);
        }
        veModel->setVmState(currentConfig.name(), VmEntry::State::Exporting);

        connect(job, &ExportJob::finished, this, [this](KJob *kjob) {
            auto *exportJob = qobject_cast<ExportJob *>(kjob);
            if (!exportJob)
                return;

            const QString vmName = exportJob->vmName();
            veModel->setVmState(vmName, VmEntry::State::Stopped);

            if (exportJob->error() == KJob::KilledJobError) {
                statusBar()->showMessage(i18n("Operation cancelled."));
            } else if (exportJob->error()) {
                const QString message = i18n("Export of VM '%1' failed: %2", vmName, exportJob->errorText());
                statusBar()->showMessage(message);
                notifyEvent(u"taskFailed"_s, vmName, message, true);
            } else {
                const QString message = i18n("VM '%1' exported successfully.", vmName);
                statusBar()->showMessage(message);
                notifyEvent(u"taskFinished"_s, vmName, message);
            }

            if (currentConfig.name() == vmName) {
                updateDetails();
            }
            updateActionStates();

            exportJob->deleteLater();
        });

        job->start();

        statusBar()->showMessage(i18n("Exporting VM '%1'…", currentConfig.name()));
        updateActionStates();
        updateDetails();
    }
}

void MainWindow::importVM()
{
    const QString filePath = QFileDialog::getOpenFileName(this,
                                                          i18n("Import Virtual Machine"),
                                                          QDir::homePath(),
                                                          i18n("KEMU Portable Archives (*.kemu.tar.zst);;OVA Files (*.ova);;All "
                                                               "Files (*)"));

    if (filePath.isEmpty())
        return;

    importFromPath(filePath);
}

void MainWindow::openFiles(const QStringList &paths)
{
    for (const QString &path : paths) {
        if (!QFileInfo(path).isFile()) {
            KMessageBox::error(this, i18n("The file %1 does not exist.", path), i18nc("@title:window", "Open File"));
            continue;
        }
        if (path.endsWith(QString::fromLatin1(TemplatesSettingsPage::PackageSuffix), Qt::CaseInsensitive)) {
            openSettingsPage(SettingsDialog::Templates, path);
            continue;
        }
        if (!path.endsWith(u".ova"_s, Qt::CaseInsensitive) && !path.endsWith(u".kemu.tar.zst"_s, Qt::CaseInsensitive)) {
            KMessageBox::error(this,
                               i18n("KEMU opens KEMU archives (.kemu.tar.zst), OVA files and template packages (%1). %2 is none of them.",
                                    QString::fromLatin1(TemplatesSettingsPage::PackageSuffix),
                                    path),
                               i18nc("@title:window", "Open File"));
            continue;
        }
        importFromPath(path);
    }
}

void MainWindow::importFromPath(const QString &filePath)
{
    if (filePath.endsWith(u".ova"_s, Qt::CaseInsensitive)) {
        importOVA(filePath);
        return;
    }

    const QString vmBaseDir = getVmBaseDir().absolutePath();

    auto *job = new ImportJob(filePath, vmBaseDir, this);
    if (jobTracker) {
        jobTracker->registerJob(job);
    }
    activeImports.append(job);

    connect(job, &ImportJob::finished, this, [this](KJob *kjob) {
        auto *importJob = qobject_cast<ImportJob *>(kjob);
        if (!importJob)
            return;

        activeImports.removeOne(importJob);

        if (importJob->error() == KJob::KilledJobError) {
            statusBar()->showMessage(i18n("Operation cancelled."));
        } else if (importJob->error()) {
            const QString message = i18n("Import failed: %1", importJob->errorText());
            statusBar()->showMessage(message);
            notifyEvent(u"taskFailed"_s, QString(), message, true);

        } else {
            const QString vmDir = getVmDir(importJob->vmName()).absolutePath();

            VMConfig config = loadVmConfig(vmDir);

            // config.json comes from the archive and is untrusted input.
            const QStringList dropped = config.dropUntrustedSettings(QDir(vmDir));

            const QStringList used = veModel->usedMacAddresses();
            if (SettingsDialog::importRegenerateMac() || used.contains(config.macAddress(), Qt::CaseInsensitive))
                config.setMacAddress(Utils::generateRandomMac(used));

            // A KWallet entry of its own; the password is asked at the first
            // start. The source VM may still be here and use the old one.
            if (config.isEncrypted())
                config.setDiskKeyId(QUuid::createUuid().toString(QUuid::WithoutBraces));

            // The archive keeps its identity unless the source VM is still here.
            const QList<QUuid> usedUuids = veModel->vmUuids().values();
            if (!config.uuid().isNull() && usedUuids.contains(config.uuid()))
                config.regenerateUuid(usedUuids);

            // Always rewrite: this also regenerates qemu.sh, which is not part
            // of the archive because it contains host paths.
            saveVmConfig(vmDir, config);

            const QString message = i18n("VM '%1' imported successfully.", importJob->vmName());
            statusBar()->showMessage(message);
            notifyEvent(u"taskFinished"_s, importJob->vmName(), message);
            loadVmList();
            selectVmByName(importJob->vmName());

            if (!dropped.isEmpty()) {
                KMessageBox::information(this,
                                         i18n("The archive contained settings that refer to files or QEMU options on the "
                                              "machine it was exported from. They have been cleared:\n\n%1\n\n"
                                              "Set them again in the VM settings if you need them.",
                                              dropped.join(u", "_s)),
                                         i18n("Imported Settings Cleared"));
            }
        }

        importJob->deleteLater();
    });

    job->start();
    statusBar()->showMessage(i18n("Importing VM…"));
}

void MainWindow::saveScreenshot()
{
    const QString vmName = currentConfig.name();
    if (vmName.isEmpty() || !veModel->isRunning(vmName))
        return;

    if (auto *viewer = m_runtimeManager->viewerWindow(vmName)) {
        viewer->saveScreenshot();
        return;
    }

    if (!vmSupportsScreendump()) {
        KMessageBox::information(this, i18n("Open the D-Bus viewer to capture a 3D-accelerated VM."), i18n("Screenshot Not Available"));
        return;
    }

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !entry->qmpClient || !entry->qmpClient->isConnected()) {
        KMessageBox::error(this, monitorNotReadyText(vmName));
        return;
    }

    const QString dumpPath = getVmBaseDir().filePath(vmName) + u"/screenshot_save.ppm"_s;

    QJsonObject args;
    args.insert(u"filename"_s, dumpPath);
    const QMPResult result = entry->qmpClient->sendCommandSync(u"screendump"_s, args, 5000);

    if (!result.success) {
        KMessageBox::error(this, i18n("Could not capture screenshot: %1", result.errorMessage), i18n("Screenshot Failed"));
        return;
    }

    const QImage image(dumpPath);
    QFile::remove(dumpPath);

    if (image.isNull()) {
        KMessageBox::error(this, i18n("The captured image could not be loaded."), i18n("Screenshot Failed"));
        return;
    }

    const QString picturesDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString defaultName = u"%1/%2_%3.png"_s.arg(picturesDir, vmName, QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss"_s));

    const QString filePath = QFileDialog::getSaveFileName(this, i18n("Save Screenshot"), defaultName, i18n("PNG Image (*.png);;JPEG Image (*.jpg *.jpeg)"));

    if (filePath.isEmpty())
        return;

    QByteArray format = "PNG";
    if (filePath.endsWith(u".jpg"_s, Qt::CaseInsensitive) || filePath.endsWith(u".jpeg"_s, Qt::CaseInsensitive)) {
        format = "JPEG";
    }

    if (image.save(filePath, format.constData())) {
        statusBar()->showMessage(i18n("Screenshot saved to %1", filePath));
    } else {
        KMessageBox::error(this, i18n("Failed to save screenshot to %1", filePath), i18n("Error"));
    }
}

void MainWindow::reconnectViewer()
{
    const QString vmName = selectedVmName();
    if (vmName.isEmpty())
        return;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !m_runtimeManager->hasLiveQemu(vmName))
        return;

    if (m_runtimeManager->hasViewer(vmName)) {
        statusBar()->showMessage(i18n("Viewer is already running for '%1'.", vmName));
        return;
    }

    // startDbusViewer() only reports that the handshake was initiated;
    // finishDbusViewer() clears the headless flag once it succeeds.
    statusBar()->showMessage(i18n("Connecting viewer to '%1'…", vmName));
    startDbusViewer(vmName);
}

void MainWindow::onVmStarted(const QString &vmName, bool headless, bool deployment)
{
    m_startingVms.remove(vmName);
    if (deployment) {
        const bool unattended = isUnattendedDeployment(vmName);

        statusBar()->showMessage(unattended ? i18n("Deploying '%1' - unattended installation running…", vmName)
                                            : i18n("Installing '%1' - finish the installation in the VM window, then shut the guest down.", vmName));

        // The serial log is the only progress view an unattended run has, and
        // it is written whether or not a window is shown.
        if (unattended)
            showDeploymentLog(vmName, /*allowMissing=*/true);
    } else {
        statusBar()->showMessage(i18n("VM '%1' started.", vmName));
    }

    updateDetails();
    updateActionStates();

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry)
        return;

    // Last: startDbusViewer() needs the QMP client to exist. Its retry loop
    // covers the asynchronous socket wait inside the manager.
    if (!headless) {
        QTimer::singleShot(500, this, [this, vmName]() {
            startDbusViewer(vmName);
        });
    }
}

void MainWindow::onVmStartFailed(const QString &vmName, const QString &reason, int exitCode, KProcess::ExitStatus exitStatus, const QByteArray &stderrTail)
{
    m_startingVms.remove(vmName);
    if (!reason.isEmpty())
        KMessageBox::error(dialogParentFor(vmName), reason, i18nc("@title:window", "Start Failed"));
    else
        showQemuFailureDialog(vmName, /*startupFailed=*/true, exitCode, exitStatus, stderrTail);
    checkQuitWhenDone();

    if (selectedVmName() == vmName) {
        updateDetails();
        updateActionStates();
    }
}

void MainWindow::onVmExited(const VmRuntimeManager::ExitInfo &info)
{
    // A trim still running ends with the guest agent; its answer may never
    // come once the agent is gone.
    m_freeingBlocks.remove(info.vmName);

    // A deployment the user aborted: we killed QEMU ourselves, so this is not
    // a failure. abortDeployment() started this, finish it now that the
    // process is gone and the runtime has been torn down.
    if (m_pendingDeploymentAbort.contains(info.vmName)) {
        finishDeploymentAbort(info.vmName, m_pendingDeploymentAbort.take(info.vmName));
        return;
    }

    if (info.wasDeploying && info.abnormal && !info.userInitiated) {
        // showQemuFailureDialog() below tells the details.
        m_failedDeployments.insert(info.vmName, QString());
        notifyEvent(u"deploymentFailed"_s, info.vmName, i18n("The deployment failed: QEMU ended unexpectedly (exit code %1).", info.exitCode), true);
        showQemuFailureDialog(info.vmName, /*startupFailed=*/false, info.exitCode, info.exitStatus, info.stderrTail);
        abortDeployment(info.vmName, false);
    } else if (info.wasDeploying) {
        finalizeDeployment(info.vmName);
    } else if (info.savestatePresent && !info.abnormal) {
        statusBar()->showMessage(i18n("VM '%1' state saved.", info.vmName));
        notifyEvent(u"stateSaved"_s, info.vmName, i18n("The state was saved. The next start resumes where it left off."));
    } else if (info.abnormal && !info.userInitiated && !info.startupFailureAlreadyShown) {
        // Before the dialog, which blocks until it is closed.
        notifyEvent(u"vmCrashed"_s, info.vmName, i18n("QEMU ended unexpectedly (exit code %1).", info.exitCode), true);
        showQemuFailureDialog(info.vmName, /*startupFailed=*/false, info.exitCode, info.exitStatus, info.stderrTail);
    } else if (info.changesDiscarded) {
        statusBar()->showMessage(i18n("VM '%1' stopped, its changes discarded.", info.vmName));
        if (!info.startupFailureAlreadyShown)
            notifyEvent(u"vmStopped"_s, info.vmName, i18n("The virtual machine has shut down. Its changes were discarded."));
    } else {
        statusBar()->showMessage(i18n("VM '%1' stopped.", info.vmName));
        if (!info.startupFailureAlreadyShown)
            notifyEvent(u"vmStopped"_s, info.vmName, i18n("The virtual machine has shut down."));
    }

    if (info.shutdownHostWithGuest && info.guestPoweredOff && !info.abnormal && !info.wasDeploying) {
        // Queued: the remaining exit handling must not wait on the dialog.
        QTimer::singleShot(0, this, [this, vmName = info.vmName] {
            offerHostShutdown(vmName);
        });
    }

    if (selectedVmName() == info.vmName) {
        updateDetails();
        updateActionStates();
        if (perfMonitor) {
            perfMonitor->clearHistory();
            perfMonitor->setActive(false);
        }
    }
}

void MainWindow::onPerfSample(const QString &vmName, int channel, double value)
{
    if (selectedVmName() != vmName || !perfMonitor)
        return;

    static const PerformanceMonitorWidget::Channel channels[] = {PerformanceMonitorWidget::Cpu, PerformanceMonitorWidget::Ram, PerformanceMonitorWidget::Io};
    if (channel >= 0 && channel < 3)
        perfMonitor->addSample(channels[channel], value);
}

void MainWindow::onTreeSelectionChanged()
{
    onVmSelectionChanged();
}

void MainWindow::onTreeDoubleClicked(const QModelIndex &index)
{
    const int itemType = index.data(VirtualEnvironmentModel::ItemTypeRole).toInt();

    if (itemType == VirtualEnvironmentModel::Folder) {
        veTreeView->setExpanded(index, !veTreeView->isExpanded(index));
        return;
    }

    const QString vmName = index.data(VirtualEnvironmentModel::VmNameRole).toString();
    const VmEntry *entry = veModel->entryByName(vmName);

    // Deploying counts as live: QEMU is up. Falling through to startVM() would
    // only produce a "busy" error, when what the user wants is to watch.
    const bool isLive = entry && (entry->state == VmEntry::State::Running || entry->state == VmEntry::State::Deploying);

    if (!isLive) {
        startVM();
        return;
    }

    if (entry->state == VmEntry::State::Deploying && isUnattendedDeployment(vmName)) {
        // Nothing to interact with on an unattended run: the serial log is
        // the thing to watch, whether or not a window happens to be open.
        showDeploymentLog(vmName);
        return;
    }

    // VM is running headless: reconnect viewer
    if (entry->isHeadless && !m_runtimeManager->hasViewer(vmName))
        reconnectViewer();
}

void MainWindow::onDropCompleted()
{
    saveFolderStructure();
}

void MainWindow::showContextMenu(const QPoint &pos)
{
    const QModelIndex idx = veTreeView->indexAt(pos);
    QMenu contextMenu(this);

    if (idx.isValid()) {
        const int itemType = idx.data(VirtualEnvironmentModel::ItemTypeRole).toInt();

        if (itemType == VirtualEnvironmentModel::Folder) {
            auto *renameAction = contextMenu.addAction(QIcon::fromTheme(u"edit-rename"_s), i18n("Rename Folder"));
            connect(renameAction, &QAction::triggered, this, &MainWindow::renameFolder);

            auto *deleteAction = contextMenu.addAction(QIcon::fromTheme(u"edit-delete"_s), i18n("Delete Folder"));
            connect(deleteAction, &QAction::triggered, this, &MainWindow::deleteFolder);
            deleteAction->setEnabled(veModel->rowCount(idx) == 0);

            contextMenu.addSeparator();
            contextMenu.addAction(actionCollection()->action(u"vm_new"_s));

        } else {
            const QString vmName = idx.data(VirtualEnvironmentModel::VmNameRole).toString();
            const VmEntry *entry = veModel->entryByName(vmName);
            const bool isRunning = entry && entry->state == VmEntry::State::Running;
            const bool isDeploying = entry && entry->state == VmEntry::State::Deploying;
            const bool isShrinking = entry && entry->state == VmEntry::State::Shrinking;

            if (isShrinking) {
                auto *infoAction = contextMenu.addAction(QIcon::fromTheme(u"view-refresh"_s), i18n("Compacting disk…"));
                infoAction->setEnabled(false);
            } else if (entry && entry->state == VmEntry::State::Flattening) {
                auto *infoAction = contextMenu.addAction(QIcon::fromTheme(u"view-refresh"_s), i18n("Making independent…"));
                infoAction->setEnabled(false);
            } else if (entry && (entry->state == VmEntry::State::Encrypting || entry->state == VmEntry::State::Decrypting)) {
                auto *infoAction = contextMenu.addAction(QIcon::fromTheme(u"view-refresh"_s),
                                                         entry->state == VmEntry::State::Encrypting ? i18n("Encrypting…") : i18n("Decrypting…"));
                infoAction->setEnabled(false);
            } else if (isDeploying) {
                auto *logAction = contextMenu.addAction(QIcon::fromTheme(u"text-x-log"_s), i18n("Show Deployment Log"));
                connect(logAction, &QAction::triggered, this, [this, vmName]() {
                    showDeploymentLog(vmName);
                });
                contextMenu.addSeparator();
                const QAction *originalPoweroffAction = actionCollection()->action(u"vm_poweroff"_s);
                QAction *customPoweroffAction = contextMenu.addAction(originalPoweroffAction->icon(), i18n("Abort Deployment"));
                connect(customPoweroffAction, &QAction::triggered, originalPoweroffAction, &QAction::trigger);
            } else if (entry && entry->state == VmEntry::State::Cloning) {
                auto *infoAction = contextMenu.addAction(QIcon::fromTheme(u"edit-copy"_s), i18n("Cloning…"));
                infoAction->setEnabled(false);
            } else if (!isRunning) {
                contextMenu.addAction(actionCollection()->action(u"vm_start"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_start_headless"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_start_discard"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_edit"_s));
                contextMenu.addSeparator();
                contextMenu.addAction(actionCollection()->action(u"vm_clone"_s));
                if (entry && entry->config.isLinkedClone())
                    contextMenu.addAction(actionCollection()->action(u"vm_make_independent"_s));
                contextMenu.addSeparator();
                contextMenu.addAction(actionCollection()->action(u"vm_export"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_manage_snapshots"_s));
                contextMenu.addSeparator();
                contextMenu.addAction(actionCollection()->action(u"vm_delete"_s));
                // The log outlives the deployment: keep it reachable for a
                // post-mortem on a cloud-init run that never finished.
                if (QFile::exists(deploymentLogPath(vmName))) {
                    contextMenu.addSeparator();
                    auto *logAction = contextMenu.addAction(QIcon::fromTheme(u"text-x-log"_s), i18n("Show Deployment Log"));
                    connect(logAction, &QAction::triggered, this, [this, vmName]() {
                        showDeploymentLog(vmName);
                    });
                }
            } else {
                if (actionCollection()->action(u"vm_reconnect"_s)->isEnabled())
                    contextMenu.addAction(actionCollection()->action(u"vm_reconnect"_s));

                contextMenu.addAction(actionCollection()->action(u"vm_shutdown"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_reset"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_poweroff"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_shutdown_host_with_guest"_s));

                contextMenu.addSeparator();

                contextMenu.addAction(actionCollection()->action(u"vm_change_iso"_s));
                contextMenu.addAction(actionCollection()->action(u"vm_change_floppy"_s));

                contextMenu.addSeparator();
                contextMenu.addAction(usbActionMenu);
                contextMenu.addSeparator();
                contextMenu.addAction(actionCollection()->action(u"vm_manage_snapshots"_s));
            }
        }
    } else {
        auto *newFolderAction = contextMenu.addAction(QIcon::fromTheme(u"folder-new"_s), i18n("New Folder"));
        connect(newFolderAction, &QAction::triggered, this, &MainWindow::createFolder);
        contextMenu.addSeparator();
        contextMenu.addAction(actionCollection()->action(u"vm_new"_s));
        contextMenu.addSeparator();
        contextMenu.addAction(actionCollection()->action(u"vm_import"_s));
    }

    contextMenu.exec(veTreeView->viewport()->mapToGlobal(pos));
}

void MainWindow::showCommand()
{
    if (currentConfig.name().isEmpty())
        return;

    const QemuNetworkContext netCtx = m_runtimeManager->createQemuNetworkContext(currentConfig);

    const VirtualNetwork net = (m_networkManager && currentConfig.networkMode() == VMSpecs::NetworkMode::VirtualNetwork)
        ? m_networkManager->network(currentConfig.virtualNetworkName())
        : VirtualNetwork{};

    const QString sockPath = getVmDir(currentConfig.name()).absoluteFilePath(KEMUConst::QemuMonitorSocketFileName);
    const bool portablePaths = SandboxCapabilities::instance().has(SandboxCapabilities::ExternalToolPaths);
    QString cmd = QemuCommandBuilder::buildShellScript(currentConfig,
                                                       getVmDir(currentConfig.name()),
                                                       sockPath,
                                                       netCtx,
                                                       net,
                                                       !portablePaths,
                                                       SettingsDialog::qemuSeccompSandbox());

    if (!portablePaths) {
        cmd.prepend(
            i18n("# NOTE: this build ships its own tools. The paths below are only\n"
                 "# valid inside the application; run this script from the VM\n"
                 "# directory with QEMU installed on your system.\n\n"));
    }

    QDialog d(this);
    d.setWindowTitle(i18n("QEMU Command Line"));
    auto *l = new QVBoxLayout(&d);

    auto *t = new QTextEdit();
    t->setPlainText(cmd);
    t->setReadOnly(true);
    t->setFont(QFont(u"monospace"_s, 10));
    l->addWidget(t);

    if (cmd.contains("UEFI_CODE_NOT_FOUND"_L1) || cmd.contains("VM_VARS_FILE_MISSING"_L1)) {
        const QString warnText = currentConfig.useSecureBoot() ? i18n(
                                                                     "WARNING: UEFI Secure Boot firmware not found! "
                                                                     "Make sure a Secure Boot-capable OVMF package is "
                                                                     "installed on the host "
                                                                     "or set a custom path in the settings.")
                                                               : i18n(
                                                                     "WARNING: UEFI files missing! "
                                                                     "Make sure 'edk2-ovmf' is installed on the host "
                                                                     "or set a custom path in the settings.");
        auto *warn = new QLabel(warnText);
        warn->setWordWrap(true);
        l->addWidget(warn);
    }

    auto *btnLayout = new QHBoxLayout();
    auto *btnCopy = new QPushButton(QIcon::fromTheme(u"edit-copy"_s), i18n("Copy"));
    connect(btnCopy, &QPushButton::clicked, this, [cmd]() {
        QApplication::clipboard()->setText(cmd);
    });

    auto *btnClose = new QPushButton(QIcon::fromTheme(u"dialog-close"_s), i18n("Close"));
    connect(btnClose, &QPushButton::clicked, &d, &QDialog::accept);

    btnLayout->addStretch();
    btnLayout->addWidget(btnCopy);
    btnLayout->addWidget(btnClose);
    l->addLayout(btnLayout);

    d.resize(700, 400);
    d.exec();
}

void MainWindow::startVM(bool headless)
{
    startVmRun(headless, false);
}

void MainWindow::startVMDiscardingChanges()
{
    startVmRun(false, true);
}

void MainWindow::startVmRun(bool headless, bool discard)
{
    const QString vmName = currentConfig.name();
    if (vmName.isEmpty())
        return;

    const QString vmDirPath = getVmDir(vmName).absolutePath();

    const bool isResume = SaveStateManager::hasSavestate(vmDirPath, vmName);
    if (veModel->isBusy(vmName) && !isResume) {
        KMessageBox::error(this, i18n("The VM '%1' is currently busy.", vmName), i18n("Busy"));
        return;
    }

    const QString linkBlocker = linkBlockReason(veModel->entryByName(vmName));
    if (!linkBlocker.isEmpty()) {
        KMessageBox::error(this, linkBlocker, i18nc("@title:window", "Cannot Start VM"));
        return;
    }

    if (const QString blocker = discard ? discardBlockReason(veModel->entryByName(vmName)) : QString(); !blocker.isEmpty()) {
        KMessageBox::error(this, blocker, i18nc("@title:window", "Cannot Start in Rollback Mode"));
        return;
    }

    if (!currentConfig.isEncrypted()) {
        continueStartVM(headless, {}, discard);
        return;
    }

    m_startingVms.insert(vmName);
    requestDiskKey(vmName,
                   i18n("The system disk of '%1' is encrypted. Enter the password to start it.", vmName),
                   [this, vmName, headless](std::optional<QByteArray> key) {
                       m_startingVms.remove(vmName);
                       // Also when the start stops short below.
                       QTimer::singleShot(0, this, &MainWindow::checkQuitWhenDone);
                       if (!key)
                           return;
                       // The wallet may have taken a while to open.
                       if (currentConfig.name() != vmName)
                           selectVmByName(vmName);
                       if (currentConfig.name() != vmName || veModel->isBusy(vmName))
                           return;
                       continueStartVM(headless, *key, false);
                   });
}

void MainWindow::continueStartVM(bool headless, const QByteArray &diskKey, bool discard)
{
    const QString vmName = currentConfig.name();
    const QString vmDirPath = getVmDir(vmName).absolutePath();

    // Reset failure-handling state from any previous attempt of this VM.
    m_runtimeManager->runtimeFor(vmName).resetRunState();

    // Headless or not, every VM runs with the D-Bus display.
    if (!VMConfig::isViewerAvailable()) {
        KMessageBox::error(this,
                           i18n("'%1' cannot start: this QEMU lacks the D-Bus display that KEMU's viewer needs. "
                                "Settings → System → Capabilities lists what it lacks.",
                                vmName),
                           i18n("Viewer Unavailable"));
        return;
    }

    if (!VMConfig::isGpuTypeAvailable(currentConfig.gpuType())) {
        const auto fallback = VMConfig::fallbackGpuType();
        const auto answer = KMessageBox::questionTwoActions(this,
                                                            i18n("The graphics adapter configured for '%1' is not available in this QEMU. "
                                                                 "Switch this VM to '%2'?",
                                                                 vmName,
                                                                 VMConfig::toUIString(fallback)),
                                                            i18n("Graphics Adapter Unavailable"),
                                                            KGuiItem(i18n("Switch and Start"), u"video-display"_s),
                                                            KStandardGuiItem::cancel());
        if (answer != KMessageBox::PrimaryAction)
            return;

        currentConfig.setGpuType(fallback);
        saveVmConfig(vmDirPath, currentConfig);
    }

    // Pre-flight: a missing tool must not leave half-started helpers behind.
    if (currentConfig.useTpm() && !requireTool(ExternalTools::Swtpm))
        return;
    // A plain TPM state of an encrypted VM is moved over before the start.
    if (currentConfig.useTpm() && currentConfig.isEncrypted() && TpmState::encryptionOf(QDir(vmDirPath)) == TpmState::Encryption::Plain
        && !requireTool(ExternalTools::SwtpmIoctl))
        return;
    if (!currentConfig.sharedPath().isEmpty() && currentConfig.osFamily() == VMSpecs::OsFamily::Windows && !requireTool(ExternalTools::Virtiofsd))
        return;
    if (currentConfig.useUefi()
        && (!requireUefiFirmware(vmDirPath, currentConfig, dialogParentFor(vmName))
            || !matchUefiVarsToSecureBoot(vmDirPath, currentConfig, dialogParentFor(vmName))))
        return;

    // After the checks above, which may still rewrite the UEFI variables.
    if (discard && !prepareDiscardRun(vmName, vmDirPath))
        return;

    auto *chain = new StartupChain(this);

    if (currentConfig.useTpm()) {
        chain->then([this, vmName, diskKey](auto done) {
            m_runtimeManager->startSwtpmAsync(vmName, diskKey, reportingDone(vmName, std::move(done)));
        });
    }
    if (!currentConfig.sharedPath().isEmpty() && currentConfig.osFamily() == VMSpecs::OsFamily::Windows
        && !m_runtimeManager->runtimeFor(vmName).discardDetachesShare) {
        chain->then([this, vmName](auto done) {
            m_runtimeManager->startVirtiofsdAsync(vmName, reportingDone(vmName, std::move(done)));
        });
    }

    // Network setup is synchronous: the switch and the user-mode stack run
    // in-process and hand out their descriptor immediately.
    int resolvedNetworkFd = -1;
    if (currentConfig.networkCard() != VMSpecs::NetworkCard::None) {
        if (currentConfig.networkMode() == VMSpecs::NetworkMode::VirtualNetwork) {
            QString reason;
            resolvedNetworkFd = m_runtimeManager->ensureNetworkRunning(currentConfig.virtualNetworkName(),
                                                                       vmName,
                                                                       currentConfig.effectiveDnsHostname(),
                                                                       Utils::macAddressToBytes(currentConfig.macAddress()),
                                                                       &reason);
            if (resolvedNetworkFd < 0) {
                if (!reason.isEmpty())
                    KMessageBox::error(dialogParentFor(vmName), reason, i18nc("@title:window", "Network Error"));
                delete chain;
                m_runtimeManager->tearDown(vmName);
                return;
            }
        } else {
            QString reason;
            if (!m_runtimeManager->ensureUserModeNetwork(currentConfig, &reason)) {
                if (!reason.isEmpty())
                    KMessageBox::error(dialogParentFor(vmName), reason, i18nc("@title:window", "Network Error"));
                delete chain;
                m_runtimeManager->tearDown(vmName);
                return;
            }
        }
    }

    m_startingVms.insert(vmName);
    chain->run([this, vmName, headless, resolvedNetworkFd, diskKey](bool ok) {
        if (!ok) {
            m_startingVms.remove(vmName);
            m_runtimeManager->tearDown(vmName);
            checkQuitWhenDone();
            return;
        }

        VmRuntimeManager::LaunchRequest req;
        req.vmName = vmName;
        req.headless = headless;
        req.networkFd = resolvedNetworkFd;
        req.diskKey = diskKey;
        m_runtimeManager->launch(req);
    });
}

bool MainWindow::prepareDiscardRun(const QString &vmName, const QString &vmDirPath)
{
    VmRuntimeInfo &rt = m_runtimeManager->runtimeFor(vmName);

    if (!currentConfig.sharedPath().isEmpty() && currentConfig.osFamily() == VMSpecs::OsFamily::Windows
        && !DiscardOverlays::virtiofsdReadOnly(ExternalTools::instance().path(ExternalTools::Virtiofsd))) {
        const auto answer = KMessageBox::questionTwoActions(dialogParentFor(vmName),
                                                            i18n("This virtiofsd cannot share the folder of '%1' read-only, so the guest could change "
                                                                 "it. Start without the shared folder?",
                                                                 vmName),
                                                            i18nc("@title:window", "Shared Folder"),
                                                            KGuiItem(i18n("Start Without Shared Folder"), u"document-revert"_s),
                                                            KStandardGuiItem::cancel());
        if (answer != KMessageBox::PrimaryAction)
            return false;
        rt.discardDetachesShare = true;
    }

    const QDir vmDir(vmDirPath);
    const QString vars = currentConfig.useUefi() ? vmDir.filePath(KEMUConst::OvmfVarsFileName) : QString();
    QString error;
    std::optional<DiscardOverlays::Run> run = DiscardOverlays::prepare(vmDirPath,
                                                                       QemuCommandBuilder::writableImages(currentConfig, vmDir),
                                                                       vars,
                                                                       currentConfig.useTpm(),
                                                                       ExternalTools::instance().path(ExternalTools::QemuImg),
                                                                       &error);
    if (!run) {
        rt.discardDetachesShare = false;
        KMessageBox::error(dialogParentFor(vmName), error, i18nc("@title:window", "Cannot Start in Rollback Mode"));
        return false;
    }
    rt.discard = std::move(run);
    return true;
}

void MainWindow::startVMHeadless()
{
    startVM(true);
}

void MainWindow::shutdownVM()
{
    shutdownVMByName(currentConfig.name());
}

void MainWindow::resetVM()
{
    resetVMByName(currentConfig.name());
}

void MainWindow::powerOffVM()
{
    powerOffVMByName(currentConfig.name());
}

void MainWindow::saveStateVM()
{
    saveStateVMByName(currentConfig.name());
}

void MainWindow::discardSavedState()
{
    discardSavedStateForVm(currentConfig.name());
}

void MainWindow::onQMPEvent(const QString &vmName, const QString &eventName, const QJsonObject &data)
{
    qCDebug(KEMU) << "QMP Event for" << vmName << ":" << eventName << data;

    // Pause/resume events that occur as part of a save-state operation are
    // internal bookkeeping. The user already sees the "Saving state…"
    // subtitle and the Saved-style icon, so no extra status-bar noise.
    const VmEntry *entry = veModel->entryByName(vmName);
    const bool isSaving = entry && entry->state == VmEntry::State::Saving;

    if (eventName == u"MIGRATION"_s) {
        const QString status = data.value(u"status"_s).toString();
        // Incoming-migration completion on the resume path. The guest was
        // saved in a paused state (save() issued 'stop' before migrate), so it
        // stays paused until we 'cont'. Doing it here - not on QMP connect -
        // closes the race where QMP is up before the migration has finished.
        auto *rt = m_runtimeManager->runtime(vmName);
        if (status == u"completed"_s && rt && std::exchange(rt->resumingFromSavestate, false)) {
            if (const VmEntry *e = veModel->entryByName(vmName); e && e->qmpClient) {
                e->qmpClient->sendCommand(u"cont"_s, {}, [vmName](QMPResult r) {
                    if (!r.success)
                        qCWarning(KEMU) << "Could not resume" << vmName << "from savestate:" << r.errorMessage;
                });
            }
            // The guest clock stopped when the state was saved. The agents'
            // ports came back with the state; ask, in case no event says so.
            m_runtimeManager->refreshAgentPorts(vmName);
            m_runtimeManager->requestGuestTimeSync(vmName);
        }
        return;
    }

    if (eventName == u"RESET"_s) {
        if (auto *window = m_runtimeManager->viewerWindow(vmName))
            window->guestRestarted();
        return;
    }

    if (eventName == u"SHUTDOWN"_s) {
        statusBar()->showMessage(i18n("VM '%1' is shutting down…", vmName));
        return;
    }

    if (eventName == u"GUEST_CRASHED"_s) {
        // During a save-state operation a "crash" event would be a confusing
        // duplicate of the save-state failure dialog. Suppress it; the save
        // path surfaces the real reason.
        if (isSaving)
            return;
        notifyEvent(u"vmCrashed"_s, vmName, i18n("The virtual machine '%1' has crashed.", vmName), true);
        return;
    }

    if (eventName == u"STOP"_s) {
        if (isSaving || m_suspendInProgress)
            return;
        statusBar()->showMessage(i18n("VM '%1' paused.", vmName));
        return;
    }

    if (eventName == u"RESUME"_s) {
        // Sent when SaveStateManager resumes the guest after a failed save.
        // QEMU does not roll back on its own here: we paused the guest before
        // migrating, so it has no running state to restore.
        if (isSaving || m_suspendInProgress)
            return;
        statusBar()->showMessage(i18n("VM '%1' resumed.", vmName));
        return;
    }

    if (eventName == u"DEVICE_TRAY_MOVED"_s) {
        if (data.value(u"id"_s).toString() != u"cdrom0"_s)
            return;
        if (!data.value(u"tray-open"_s).toBool())
            return;

        // Operate on the affected VM's own config, not on the selection.
        VmEntry *e = veModel->entryByName(vmName);
        if (!e || e->config.isoPath().isEmpty())
            return;

        VMConfig cfg = e->config;
        cfg.setISOPath({});
        saveVmConfig(getVmDir(vmName).absolutePath(), cfg);
        veModel->updateConfig(vmName, cfg);
        pushMediaStateToViewer(vmName);

        if (currentConfig.name() == vmName) {
            currentConfig = cfg;
            updateDetails();
        }

        statusBar()->showMessage(i18n("VM '%1' ejected the ISO.", vmName));
        return;
    }

    if (eventName == u"NETDEV_STREAM_CONNECTED"_s || eventName == u"NETDEV_STREAM_DISCONNECTED"_s) {
        if (data.value(u"netdev-id"_s).toString() != KEMUConst::NetdevId)
            return;
        if (auto *win = m_runtimeManager->viewerWindow(vmName))
            win->setNetworkLinkState(eventName == u"NETDEV_STREAM_CONNECTED"_s, false);
        return;
    }
}

void MainWindow::onQmpReady(const QString &vmName)
{
    const VmEntry *e = veModel->entryByName(vmName);
    if (!e || !e->qmpClient)
        return;

    // QEMU always starts with the link up; restore a persisted "cable out".
    if (e->config.networkCard() != VMSpecs::NetworkCard::None && !loadViewerPrefs(vmName).networkLinkUp)
        e->qmpClient->setNetworkLink(KEMUConst::NetdevId, false);

    // What goes through the monitor is possible from now on.
    if (currentConfig.name() == vmName) {
        updateActionStates();
        updateDetails();
    }
}

void MainWindow::onUsbMenuAboutToShow()
{
    populateUsbMenuFor(selectedVmName(), usbActionMenu->menu());
}

void MainWindow::onUsbActionTriggered()
{
    // The viewer's USB menu goes away with the VM, also while QEMU is asked.
    const QPointer<QAction> action = qobject_cast<QAction *>(sender());
    if (!action)
        return;

    const QVariantList d = action->data().toList();
    const int busNum = d[0].toInt();
    const int devAddr = d[1].toInt();
    const QString busKey = d[2].toString();
    const QString qemuId = d[3].toString();
    const QString vmName = d.size() > 4 ? d.value(4).toString() : selectedVmName();

    VmEntry *entry = veModel ? veModel->entryByName(vmName) : nullptr;
    if (!entry || !entry->qmpClient)
        return;

    if (action->isChecked()) {
        // Attach. What KEMU may not open, QEMU may not either: say which node
        // and why, instead of QEMU's bare "failed to open".
        const QString node = UsbEnumerator::devicePath(busNum, devAddr);
        if (const int error = UsbEnumerator::accessError(busNum, devAddr)) {
            action->setChecked(false);
            QString text;
            if (error == ENOENT)
                text = i18n("Could not attach USB device: %1 does not exist. The device may have been unplugged or reconnected under a new address.", node);
            else if (error == EACCES || error == EPERM)
                text = i18n(
                    "Could not attach USB device: you may not open %1 for reading and writing, and so QEMU may not either.\n\n"
                    "The udev rule in the README grants this to the kvm group. Check that the rule covers this device and that you are in the group; "
                    "a new group membership only takes effect after logging in again.",
                    node);
            else
                text = i18n("Could not attach USB device: %1 cannot be opened (%2).", node, QString::fromLocal8Bit(strerror(error)));
            KMessageBox::error(this, text, i18n("USB Passthrough"));
            return;
        }

        // QEMU writes the reason to stderr before it answers, such as libusb's
        // "requires write access" or a speed the controller lacks.
        const VmRuntimeInfo *runtimeBefore = m_runtimeManager->runtime(vmName);
        const QByteArray stderrBefore = runtimeBefore ? runtimeBefore->stderrTail : QByteArray();

        const QMPResult r = entry->qmpClient->attachUsbDevice(busNum, devAddr, qemuId);
        entry = veModel->entryByName(vmName); // the command ran an event loop
        if (r.success) {
            if (entry)
                entry->attachedUsb.insert(busKey, qemuId);
        } else {
            if (action)
                action->setChecked(false);
            // Let the pipe deliver what QEMU wrote along with the reply.
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 50);
            const VmRuntimeInfo *runtimeAfter = m_runtimeManager->runtime(vmName);
            const QByteArray stderrAfter = runtimeAfter ? runtimeAfter->stderrTail : QByteArray();
            const QString qemuSays = stderrAfter.startsWith(stderrBefore) ? QString::fromLocal8Bit(stderrAfter.mid(stderrBefore.size())).trimmed() : QString();

            const QString text = i18n(
                "Could not attach USB device.\n\n%1\n\n"
                "Make sure QEMU was started with a USB controller "
                "and has permission to access /dev/bus/usb/.",
                r.errorMessage);
            if (qemuSays.isEmpty())
                KMessageBox::error(this, text, i18n("USB Passthrough"));
            else
                KMessageBox::detailedError(this, text, qemuSays, i18n("USB Passthrough"));
        }
    } else {
        // Detach
        const QMPResult r = entry->qmpClient->detachUsbDevice(qemuId);
        entry = veModel->entryByName(vmName); // the command ran an event loop
        if (r.success) {
            if (entry)
                entry->attachedUsb.remove(busKey);
        } else {
            if (action)
                action->setChecked(true);
            KMessageBox::error(this, r.errorMessage, i18n("USB Passthrough"));
        }
    }
}

void MainWindow::importOVA(const QString &filePath)
{
    // OVF requires the license terms of an appliance to be accepted before it
    // is deployed.
    if (const auto ovf = OvaImportJob::readDescriptor(filePath); ovf && !ovf->licenses.isEmpty()) {
        const QString name = ovf->name.isEmpty() ? QFileInfo(filePath).completeBaseName() : ovf->name;
        if (!LicenseAgreementDialog::ask(name, ovf->licenses, this)) {
            statusBar()->showMessage(i18n("OVA import cancelled: the license terms were not accepted."));
            return;
        }
    }

    auto *job = new OvaImportJob(filePath, getVmBaseDir().absolutePath(), 0, this);

    if (jobTracker) {
        jobTracker->registerJob(job);
    }
    activeImports.append(job);

    connect(job, &OvaImportJob::finished, this, [this](KJob *kjob) {
        auto *importJob = qobject_cast<OvaImportJob *>(kjob);
        if (!importJob)
            return;

        activeImports.removeOne(importJob);

        if (importJob->error()) {
            const QString message = i18n("OVA import failed: %1", importJob->errorText());
            statusBar()->showMessage(message);
            notifyEvent(u"taskFailed"_s, QString(), message, true);

        } else {
            VMConfig config = importJob->importedConfig();
            const QStringList used = veModel->usedMacAddresses();
            if (SettingsDialog::importRegenerateMac() || used.contains(config.macAddress(), Qt::CaseInsensitive))
                config.setMacAddress(Utils::generateRandomMac(used));
            if (config.uuid().isNull())
                config.regenerateUuid(veModel->vmUuids().values());
            const QString vmPath = getVmDir(config.name()).absolutePath();
            saveVmConfig(vmPath, config);
            if (config.useUefi())
                requireUefiFirmware(vmPath, config, this);

            const QString message = i18n("VM '%1' imported from OVA.", config.name());
            statusBar()->showMessage(message);
            notifyEvent(u"taskFinished"_s, config.name(), message);
            loadVmList();

            selectVmByName(config.name());
        }

        importJob->deleteLater();
    });

    job->start();
    statusBar()->showMessage(i18n("Importing OVA…"));
}

void MainWindow::exportOVA(const QString &filePath)
{
    if (currentConfig.isEncrypted()) {
        KMessageBox::error(this,
                           i18n("An OVA file cannot hold an encrypted disk. Export the VM as a KEMU archive, which keeps it encrypted, "
                                "or decrypt the system disk first."),
                           i18nc("@title:window", "Export VM"));
        return;
    }

    QList<OvaExportJob::DiskImage> disks;
    for (const QString &path : currentConfig.diskPaths(getVmDir(currentConfig.name()))) {
        const QemuImgProcess::ImageInfo dInfo = diskInfoFor(path);
        disks.append({path, dInfo.isValid ? dInfo.virtualSizeBytes : 0});
    }

    auto *job = new OvaExportJob(currentConfig.name(), currentConfig, disks, filePath, this);

    if (jobTracker) {
        jobTracker->registerJob(job);
    }
    veModel->setVmState(currentConfig.name(), VmEntry::State::Exporting);

    connect(job, &OvaExportJob::finished, this, [this](KJob *kjob) {
        auto *exportJob = qobject_cast<OvaExportJob *>(kjob);
        if (!exportJob)
            return;

        const QString vmName = exportJob->vmName();
        veModel->setVmState(vmName, VmEntry::State::Stopped);

        if (exportJob->error() == KJob::KilledJobError) {
            statusBar()->showMessage(i18n("Operation cancelled."));
        } else if (exportJob->error()) {
            const QString message = i18n("OVA export of VM '%1' failed: %2", vmName, exportJob->errorText());
            statusBar()->showMessage(message);
            notifyEvent(u"taskFailed"_s, vmName, message, true);
        } else {
            const QString message = i18n("VM '%1' exported as OVA.", vmName);
            statusBar()->showMessage(message);
            notifyEvent(u"taskFinished"_s, vmName, message);
        }

        if (currentConfig.name() == vmName) {
            updateDetails();
        }
        updateActionStates();

        exportJob->deleteLater();
    });

    job->start();

    statusBar()->showMessage(i18n("Exporting VM '%1' as OVA…", currentConfig.name()));
    updateActionStates();
    updateDetails();
}

void MainWindow::onAboutToSleep()
{
    m_runtimeManager->clearPausedBySuspend();
    m_suspendInProgress = true;

    auto pending = std::make_shared<int>(0);
    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (!e || e->state != VmEntry::State::Running || !e->qmpClient || !e->qmpClient->isConnected())
            continue;

        m_runtimeManager->runtimeFor(name).pausedBySuspend = true;
        ++(*pending);

        if (auto *win = m_runtimeManager->viewerWindow(name))
            win->setSuspended(true);

        e->qmpClient->sendCommand(u"stop"_s, {}, [this, pending](QMPResult) {
            if (--(*pending) == 0)
                m_sessionGuard->prepareHandled();
        });
    }

    if (*pending == 0)
        m_sessionGuard->prepareHandled();
}

void MainWindow::onWokeUp()
{
    const QStringList names = m_runtimeManager->takePausedBySuspend();

    for (const QString &name : names) {
        const VmEntry *e = veModel->entryByName(name);
        if (!e || e->state != VmEntry::State::Running || !e->qmpClient || !e->qmpClient->isConnected())
            continue;

        e->qmpClient->sendCommand(u"cont"_s, {}, nullptr);
        // The guest clock stood still while the host slept.
        m_runtimeManager->requestGuestTimeSync(name);
        if (auto *win = m_runtimeManager->viewerWindow(name))
            win->setSuspended(false);
    }
    m_suspendInProgress = false;

    if (!names.isEmpty())
        notifyEvent(u"hostSleep"_s,
                    names.size() == 1 ? names.first() : QString(),
                    names.size() == 1 ? i18n("Paused while the host slept, running again.")
                                      : i18n("Paused while the host slept, running again: %1", names.join(i18nc("@info list separator", ", "))));
}

void MainWindow::shutdownVMByName(const QString &vmName)
{
    if (!veModel->isRunning(vmName) && !(veModel->entryByName(vmName) && veModel->entryByName(vmName)->state == VmEntry::State::Deploying))
        return;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry)
        return;

    if (entry->state == VmEntry::State::Deploying) {
        confirmDeploymentAbort(vmName);
        return;
    }

    const QPointer<QMPClient> client = entry->qmpClient;
    if (!client || !client->isConnected()) {
        KMessageBox::error(dialogParentFor(vmName), monitorNotReadyText(vmName));
        return;
    }

    const VmRuntimeInfo *rt = m_runtimeManager->runtime(vmName);
    const bool viaAgent = rt && rt->guestAgent && rt->guestAgent->isConnected();
    const KGuiItem shutdownItem(i18n("Shut Down"),
                                u"system-shutdown"_s,
                                viaAgent ? i18n("Shut the guest down through its guest agent") : i18n("Send ACPI power-off signal to the guest"));

    const QString how = viaAgent ? i18n("The guest agent shuts the guest down. Unsaved work inside the guest may be lost.")
                                 : i18n(
                                       "The guest will receive an ACPI power-off signal. "
                                       "Unsaved work inside the guest may be lost if the guest OS "
                                       "does not handle the signal.");
    const auto answer = KMessageBox::questionTwoActions(dialogParentFor(vmName),
                                                        i18n("Are you sure you want to shut down '%1'?\n\n%2", vmName, how),
                                                        i18nc("@title:window", "Confirm Shutdown"),
                                                        shutdownItem,
                                                        KStandardGuiItem::cancel(),
                                                        u"ConfirmVmShutdown"_s); // remembered via kemurc
    if (answer == KMessageBox::PrimaryAction)
        shutDownConfirmed(vmName);
}

void MainWindow::shutDownConfirmed(const QString &vmName)
{
    // The question ran an event loop: the VM may have gone meanwhile.
    if (!veModel->isRunning(vmName))
        return;
    const QPointer<QMPClient> client = veModel->entryByName(vmName)->qmpClient;
    if (!client || !client->isConnected()) {
        KMessageBox::error(dialogParentFor(vmName), monitorNotReadyText(vmName));
        return;
    }

    m_runtimeManager->runtimeFor(vmName).userInitiatedShutdown = true;

    if (const QString error = requestGuestShutdown(vmName, client); !error.isEmpty()) {
        if (auto *rt = m_runtimeManager->runtime(vmName)) {
            rt->userInitiatedShutdown = false;
            rt->resumingFromSavestate = false;
        }
        KMessageBox::error(dialogParentFor(vmName), error, i18n("Shutdown Failed"));
        return;
    }

    statusBar()->showMessage(i18n("Shutting down virtual machine '%1'…", vmName));
}

void MainWindow::resetVMByName(const QString &vmName)
{
    if (!veModel->isRunning(vmName))
        return;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry)
        return;
    QPointer<QWidget> safeParentW = dialogParentFor(vmName);

    const QPointer<QMPClient> client = entry->qmpClient;
    if (!client || !client->isConnected()) {
        KMessageBox::error(safeParentW, monitorNotReadyText(vmName));
        return;
    }

    const KGuiItem resetItem(i18n("Reset"), u"system-reboot"_s, i18n("Hard-reset the virtual machine"));

    const auto answer = KMessageBox::warningTwoActions(safeParentW,
                                                       i18n("Are you sure you want to reset '%1'?\n\n"
                                                            "This is equivalent to pressing the hardware reset button. "
                                                            "Unsaved data inside the guest will be lost, "
                                                            "and the disk filesystem may become inconsistent.",
                                                            vmName),
                                                       i18nc("@title:window", "Confirm Reset"),
                                                       resetItem,
                                                       KStandardGuiItem::cancel(),
                                                       u"ConfirmVmReset"_s);

    if (answer != KMessageBox::PrimaryAction)
        return;

    const QMPResult result = client->sendCommandSync(u"system_reset"_s);

    if (!result.success) {
        KMessageBox::error(safeParentW, result.errorMessage, i18n("Reset Failed"));
        return;
    }

    statusBar()->showMessage(i18n("Virtual machine '%1' was successfully reset.", vmName));
}

void MainWindow::powerOffVMByName(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || (entry->state != VmEntry::State::Running && entry->state != VmEntry::State::Deploying))
        return;
    QPointer<QWidget> safeParentW = dialogParentFor(vmName);

    // Deployment is a separate flow: an in-progress install cannot be saved.
    if (entry->state == VmEntry::State::Deploying) {
        confirmDeploymentAbort(vmName);
        return;
    }

    const QPointer<KProcess> process = entry->qemuProcess;
    if (!process)
        return;

    // Save State requires a working QMP channel. Without it we can only
    // offer the classic two-button dialog (Force power-off / Cancel).
    const QPointer<QMPClient> client = entry->qmpClient;
    const bool canSaveState = client && client->isConnected() && saveStateBlockReason(entry).isEmpty();

    const KGuiItem saveStateItem(i18n("Save State"), u"document-save"_s, i18n("Save the running state to disk; resume exactly here on next start"));
    const KGuiItem forceStopItem(i18n("Force power-off"), u"process-stop"_s, i18n("Forcefully stop the virtual machine (may cause data loss)"));

    KMessageBox::ButtonCode answer;
    if (canSaveState) {
        answer = KMessageBox::warningTwoActionsCancel(safeParentW,
                                                      i18n("How do you want to stop '%1'?<br/><br/>"
                                                           "<b>Save State</b> suspends the VM to disk so it can resume "
                                                           "from this exact point on the next start.<br/><br/>"
                                                           "<b>Force power-off</b> is equivalent to pulling the plug "
                                                           "and may cause data loss.<br/>",
                                                           vmName),
                                                      i18nc("@title:window", "Power Off Virtual Machine"),
                                                      saveStateItem,
                                                      forceStopItem,
                                                      KStandardGuiItem::cancel(),
                                                      {},
                                                      KMessageBox::AllowLink);
    } else {
        answer = KMessageBox::warningTwoActions(safeParentW,
                                                i18n("Are you sure you want to force a power-off for '%1'? "
                                                     "This is equivalent to pulling the plug and may cause data loss.",
                                                     vmName),
                                                i18nc("@title:window", "Confirm Power Off"),
                                                forceStopItem,
                                                KStandardGuiItem::cancel(),
                                                u"ConfirmVmPowerOff"_s);
    }

    if (canSaveState && answer == KMessageBox::PrimaryAction) {
        saveStateVMByName(vmName, true);
        return;
    }

    // three-button dialog -> SecondaryAction, two-button dialog   -> PrimaryAction
    const bool forcePowerOff = (canSaveState && answer == KMessageBox::SecondaryAction) || (!canSaveState && answer == KMessageBox::PrimaryAction);
    if (forcePowerOff)
        powerOffConfirmed(vmName);
}

void MainWindow::powerOffConfirmed(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    const QPointer<KProcess> process = entry ? entry->qemuProcess : nullptr;
    if (!process)
        return;
    const QPointer<QMPClient> client = entry->qmpClient;

    m_runtimeManager->runtimeFor(vmName).userInitiatedShutdown = true;

    bool qmpSuccess = false;
    if (client && client->isConnected()) {
        const QMPResult res = client->sendCommandSync(u"quit"_s, QJsonObject(), 2000);
        qmpSuccess = res.success;
    }

    if (qmpSuccess && process->state() == KProcess::Running) {
        process->waitForFinished(3000);
    }

    if (process->state() == KProcess::Running) {
        qCWarning(KEMU) << "VM" << vmName << "did not exit gracefully. Forcing terminate (SIGTERM)!";
        process->terminate();

        if (!process->waitForFinished(2000)) {
            qCWarning(KEMU) << "VM" << vmName << "is still hanging. Forcing power-off (SIGKILL)!";
            process->kill();
        }
    }

    statusBar()->showMessage(i18n("Force power-off initiated for virtual machine '%1'…", vmName));
}

void MainWindow::saveStateVMByName(const QString &vmName, bool skipConfirm)
{
    if (vmName.isEmpty() || !veModel->isRunning(vmName))
        return;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !entry->qmpClient || !entry->qmpClient->isConnected())
        return;

    const QPointer<KProcess> process = entry->qemuProcess;
    if (!process)
        return;

    QPointer<QWidget> safeParentW = dialogParentFor(vmName);

    const QString blocker = saveStateBlockReason(entry);
    if (!blocker.isEmpty()) {
        if (!skipConfirm) {
            KMessageBox::error(safeParentW,
                               i18n("The state of '%1' cannot be saved because %2.\n\n"
                                    "QEMU cannot migrate a virtual machine with this device attached. "
                                    "Shut the VM down instead.",
                                    vmName,
                                    blocker),
                               i18nc("@title:window", "Save State Not Possible"));
        }
        return;
    }

    if (!skipConfirm) {
        const auto answer = KMessageBox::questionTwoActions(safeParentW,
                                                            i18n("Save the running state of '%1' to disk?\n\n"
                                                                 "The VM will stop. On next start it will resume exactly "
                                                                 "from this point. The disk image must not be modified "
                                                                 "while a saved state exists.",
                                                                 vmName),
                                                            i18nc("@title:window", "Save VM State"),
                                                            KGuiItem(i18n("Save State"), u"document-save"_s),
                                                            KStandardGuiItem::cancel());
        if (answer != KMessageBox::PrimaryAction)
            return;
        // The question ran an event loop: the VM may have gone meanwhile.
        entry = veModel->entryByName(vmName);
        if (!entry || !veModel->isRunning(vmName) || !entry->qmpClient || !entry->qmpClient->isConnected())
            return;
    }

    m_runtimeManager->runtimeFor(vmName).userInitiatedShutdown = true;

    veModel->setVmState(vmName, VmEntry::State::Saving);
    statusBar()->showMessage(i18n("Saving state of '%1'…", vmName));
    updateActionStates();

    // Visually mark the integrated D-Bus viewer as suspended.
    if (auto *win = m_runtimeManager->viewerWindow(vmName))
        win->setSuspended(true);

    const QString vmDirPath = getVmDir(vmName).absolutePath();

    m_saveStateManager.save(entry->qmpClient, vmDirPath, vmName, [this, vmName, safeParentW, process](bool ok, QString err) {
        if (!ok) {
            if (auto *rt = m_runtimeManager->runtime(vmName)) {
                rt->userInitiatedShutdown = false;
                rt->resumingFromSavestate = false;
            }
            if (veModel->entryByName(vmName))
                veModel->setVmState(vmName, VmEntry::State::Running);

            // Restore the viewer to its normal, interactive state.
            if (auto *win = m_runtimeManager->viewerWindow(vmName))
                win->setSuspended(false);

            if (safeParentW) {
                KMessageBox::error(safeParentW, i18n("Could not save VM state: %1", err), i18n("Save State Failed"));
            }
            updateActionStates();
            return;
        }

        const VmEntry *currentEntry = veModel->entryByName(vmName);

        if (currentEntry && currentEntry->qmpClient && currentEntry->qmpClient->isConnected()) {
            currentEntry->qmpClient->sendCommand(u"quit"_s, {}, nullptr);
        }

        veModel->setHasSavestate(vmName, true);

        QTimer::singleShot(1000, this, [this, vmName, process]() {
            if (!process || process->state() != KProcess::Running)
                return;

            qCWarning(KEMU) << "VM" << vmName << "did not exit after savestate quit; sending SIGTERM.";
            process->terminate();

            QTimer::singleShot(1000, this, [process, vmName]() {
                if (process && process->state() == KProcess::Running) {
                    qCWarning(KEMU) << "VM" << vmName << "still alive after SIGTERM; sending SIGKILL.";
                    process->kill();
                }
            });
        });
    });
}

void MainWindow::discardSavedStateForVm(const QString &vmName)
{
    if (vmName.isEmpty())
        return;

    QPointer<QWidget> safeParentW = dialogParentFor(vmName);

    const auto answer = KMessageBox::warningTwoActions(safeParentW,
                                                       i18n("Discard the saved state of '%1'?\n\n"
                                                            "The VM will boot from scratch on the next start. "
                                                            "Any unsaved work inside the suspended guest will be lost.",
                                                            vmName),
                                                       i18nc("@title:window", "Discard Saved State"),
                                                       KGuiItem(i18n("Discard"), u"edit-delete"_s),
                                                       KStandardGuiItem::cancel());
    if (answer != KMessageBox::PrimaryAction)
        return;

    const QString dir = getVmDir(vmName).absolutePath();
    if (!SaveStateManager::discardSavestate(dir, vmName)) {
        KMessageBox::error(safeParentW, i18n("Could not delete the savestate file."));
        return;
    }

    veModel->setHasSavestate(vmName, false);

    if (veModel->entryByName(vmName) && veModel->entryByName(vmName)->state == VmEntry::State::Saved)
        veModel->setVmState(vmName, VmEntry::State::Stopped);

    statusBar()->showMessage(i18n("Discarded saved state for '%1'.", vmName));
    updateActionStates();
    updateDetails();
}

void MainWindow::manageSnapshotsForVm(const QString &vmName)
{
    if (vmName.isEmpty())
        return;

    const VMConfig cfg = loadVmConfig(getVmBaseDir().filePath(vmName));

    if (cfg.diskPath().isEmpty()) {
        KMessageBox::error(dialogParentFor(vmName), i18n("No disk image configured for \"%1\".", vmName));
        return;
    }

    const VmEntry *entry = veModel->entryByName(vmName);

    if (const QString blocker = linkBlockReason(entry); !blocker.isEmpty()) {
        KMessageBox::error(dialogParentFor(vmName), blocker, i18nc("@title:window", "Snapshots"));
        return;
    }
    // A snapshot would land in an overlay that goes with the run.
    if (entry && entry->discardsChanges) {
        KMessageBox::error(dialogParentFor(vmName),
                           i18n("'%1' discards its changes in this run. Its snapshots can be managed once it is shut down.", vmName),
                           i18nc("@title:window", "Snapshots"));
        return;
    }
    // Anything but a cleanly stopped or saved VM means QEMU, a shrink job or an
    // export has the image open.
    const bool imageInUse = entry && entry->state != VmEntry::State::Stopped && entry->state != VmEntry::State::Saved;

    // No exec(): dialogParentFor() may return the viewer window, which
    // stopDbusViewer() deletes when the VM exits - taking its children with it.
    auto *dlg = new SnapshotDialog(vmName,
                                   cfg.diskPaths(getVmBaseDir().filePath(vmName)),
                                   entry ? entry->qmpClient.data() : nullptr,
                                   imageInUse,
                                   dialogParentFor(vmName));
    dlg->setLiveStateBlockReason(saveStateBlockReason(entry));
    if (cfg.isEncrypted()) {
        dlg->setEncryptedSystemDisk(
            [this, vmName](SnapshotDialog::KeyCallback done) {
                requestDiskKey(vmName, i18n("Enter the password of the system disk of '%1' to change its snapshots.", vmName), std::move(done));
            },
            [this, vmName](const QString &error) {
                handleWrongDiskPassword(vmName, error.toUtf8());
            });
    }
    connect(dlg, &SnapshotDialog::liveSnapshotReverted, this, [this, vmName] {
        m_runtimeManager->requestGuestTimeSync(vmName, true);
    });
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setModal(true);
    dlg->show();
}

void MainWindow::createNewVM()
{
    showNewVmDialog({});
}

void MainWindow::createNewVmFromImage(const QString &imagePath)
{
    if (!QFileInfo(imagePath).isFile()) {
        KMessageBox::error(this, i18n("The file %1 does not exist.", imagePath), i18nc("@title:window", "New Virtual Machine"));
        return;
    }
    showNewVmDialog(imagePath);
}

void MainWindow::showNewVmDialog(const QString &isoPath)
{
    NewVmDialog dialog(this);
    dialog.setExistingVmNames(existingVmNames());
    // Templates may have changed on disk since the last dialog.
    m_imageDatabase.load();
    dialog.setImageDatabase(&m_imageDatabase);
    dialog.setNetworkManager(m_networkManager);
    dialog.setMacUsageInfo(veModel->macUsageInfo());
    dialog.setVmUuids(veModel->vmUuids());
    if (!isoPath.isEmpty())
        dialog.setInstallerIso(isoPath);

    if (dialog.exec() != QDialog::Accepted)
        return;

    VMConfig newConfig = dialog.getResult();
    const NewVmDialog::Source source = dialog.source();
    const CloudDeployConfig cloudCfg = dialog.cloudConfig();
    QByteArray diskKey = dialog.diskPassword().toUtf8();
    const bool storeDiskKey = dialog.storeDiskPasswordInWallet();
    const auto wipeKey = qScopeGuard([&diskKey] {
        DiskEncryption::wipe(diskKey);
    });

    const QDir baseDir = getVmBaseDir();

    if (newConfig.name().isEmpty() || baseDir.exists(newConfig.name())) {
        KMessageBox::error(this, i18n("Invalid name or VM already exists."));
        return;
    }

    if (!requireTool(ExternalTools::QemuImg))
        return;

    // A cloud image is copied or converted into the VM directory; that
    // much must fit. An image still to be downloaded is checked by the
    // download, once its size is known.
    if (source == NewVmDialog::Source::CloudImage) {
        const QString imagePath = ImageDatabase::localImagePath(dialog.selectedCloudImage().url);
        QString spaceMessage;
        if (QFile::exists(imagePath) && !Utils::hasFreeSpace(baseDir.absolutePath(), Utils::allocatedSize(imagePath), &spaceMessage)) {
            KMessageBox::error(this, i18n("The virtual machine cannot be created.\n\n%1", spaceMessage));
            return;
        }
    }

    // The disk starts small and grows as the guest writes. Once the drive is
    // full, QEMU pauses the VM, so warn while it is easy to choose another.
    const qint64 diskBytes = qint64(newConfig.diskSizeGb()) * 1024 * 1024 * 1024;
    const QStorageInfo storage(baseDir.absolutePath());
    if (storage.isValid() && storage.isReady() && storage.bytesAvailable() < diskBytes) {
        const KFormat format;
        const QString text =
            i18n("The disk for '%1' may grow up to %2, but only %3 is free on the storage drive. The virtual machine will pause if the drive becomes full.",
                 newConfig.name(),
                 format.formatByteSize(double(diskBytes)),
                 format.formatByteSize(double(storage.bytesAvailable())));
        if (KMessageBox::warningContinueCancel(this, text, i18n("Low Disk Space"), KStandardGuiItem::cont(), KStandardGuiItem::cancel())
            != KMessageBox::Continue)
            return;
    }

    newConfig.ensureMacAddress(veModel->usedMacAddresses());
    if (newConfig.uuid().isNull())
        newConfig.regenerateUuid(veModel->vmUuids().values());

    if (!diskKey.isEmpty()) {
        newConfig.setDiskKeyId(QUuid::createUuid().toString(QUuid::WithoutBraces));
        // Save State is not available with encrypted disks.
        if (newConfig.exitAction() == VMSpecs::ExitAction::SaveState)
            newConfig.setExitAction(VMSpecs::ExitAction::Shutdown);
    }

    baseDir.mkdir(newConfig.name());
    const QString vmPath = baseDir.filePath(newConfig.name());
    const QString diskPath = QDir(vmPath).filePath(KEMUConst::VMDiskFileName);

    if (source != NewVmDialog::Source::CloudImage) {
        KProcess imgProcess;
        imgProcess.setOutputChannelMode(KProcess::SeparateChannels);
        imgProcess.setProgram(ExternalTools::instance().path(ExternalTools::QemuImg));
        QStringList args{u"create"_s, u"-f"_s, u"qcow2"_s};
        int keyFd = -1;
        if (!diskKey.isEmpty()) {
            keyFd = DiskEncryption::secretFd(diskKey);
            args << u"--object"_s << DiskEncryption::secretObject(keyFd) << u"-o"_s << DiskEncryption::createOptions();
            DiskEncryption::inheritFds(&imgProcess, {keyFd});
        }
        args << diskPath << u"%1G"_s.arg(newConfig.diskSizeGb());
        imgProcess.setArguments(args);
        imgProcess.start();
        if (keyFd >= 0)
            ::close(keyFd);
        // Encryption derives the key for about two seconds.
        imgProcess.waitForFinished(30000);

        if ((keyFd < 0 && !diskKey.isEmpty()) || imgProcess.exitStatus() != KProcess::NormalExit || imgProcess.exitCode() != 0) {
            KMessageBox::error(this, i18n("Failed to create disk image."));
            removeVmDir(newConfig.name());
            return;
        }
    }

    // Only once there is a disk it belongs to.
    if (storeDiskKey && newConfig.isEncrypted())
        storeDiskKeyInWallet(newConfig.name(), newConfig.diskKeyId(), QString::fromUtf8(diskKey), this);

    // The VM is created anyway: once the firmware is installed, starting it
    // creates the variable store.
    if (newConfig.useUefi())
        requireUefiFirmware(vmPath, newConfig, this);

    // ======== CLOUD DEPLOY ========
    if (source == NewVmDialog::Source::CloudImage) {
        const CloudImageInfo image = dialog.selectedCloudImage();

        const QString imageLocalPath = ImageDatabase::localImagePath(image.url);
        const bool needsDownload = !ImageDatabase::isImageCached(image.url);

        newConfig.setImageType(VMConfig::ImageType::CloudImage);
        newConfig.setDeployState(VMConfig::DeployState::Deploying);
        saveVmConfig(vmPath, newConfig);
        loadVmList();
        selectVmByName(newConfig.name());

        VmRuntimeInfo::PendingDeployment pd;
        pd.type = VmRuntimeInfo::PendingDeployment::Type::CloudImage;
        pd.imageUrl = image.url;
        pd.imageLocalPath = imageLocalPath;
        pd.cloudConfig = cloudCfg;
        pd.diskKey = diskKey;
        m_runtimeManager->runtimeFor(newConfig.name()).deployment = pd;

        veModel->setVmState(newConfig.name(), VmEntry::State::Deploying);
        updateDetails();
        updateActionStates();

        if (needsDownload) {
            statusBar()->showMessage(i18n("Deploying '%1' - downloading cloud image…", newConfig.name()));

            auto *job = new DownloadJob(image.url, imageLocalPath, this);
            jobTracker->registerJob(job);

            connect(job, &DownloadJob::statusMessage, this, [this](const QString &msg) {
                statusBar()->showMessage(msg);
            });

            connect(job, &KJob::finished, this, [this, vmName = newConfig.name()](KJob *kjob) {
                auto *dlJob = qobject_cast<DownloadJob *>(kjob);
                if (!dlJob)
                    return;

                if (dlJob->error()) {
                    const QString message = i18n("Image download for '%1' failed: %2", vmName, dlJob->errorText());
                    statusBar()->showMessage(message);
                    // A failure, not a cancellation: the abort says nothing more.
                    m_failedDeployments.insert(vmName, message);
                    notifyEvent(u"deploymentFailed"_s, vmName, message, true);
                    abortDeployment(vmName, false);
                } else {
                    QTimer::singleShot(0, this, [this, vmName]() {
                        deployCloudImage(vmName);
                    });
                }
                dlJob->deleteLater();
            });

            job->start();
        } else {
            deployCloudImage(newConfig.name());
        }
        return;
    }

    // ======== MANUAL ISO DEPLOY ========
    if (source == NewVmDialog::Source::InstallerIso) {
        newConfig.setImageType(VMConfig::ImageType::InstallerIso);
        newConfig.setDeployState(VMConfig::DeployState::Deploying);
        saveVmConfig(vmPath, newConfig);
        loadVmList();
        selectVmByName(newConfig.name());

        VmRuntimeInfo::PendingDeployment pd;
        pd.type = VmRuntimeInfo::PendingDeployment::Type::ManualIso;
        pd.diskKey = diskKey;
        m_runtimeManager->runtimeFor(newConfig.name()).deployment = pd;

        veModel->setVmState(newConfig.name(), VmEntry::State::Deploying);
        startDeployment(newConfig.name());
        return;
    }
    // ======== End Deploy ========

    saveVmConfig(vmPath, newConfig);
    loadVmList();

    selectVmByName(newConfig.name());
    statusBar()->showMessage(i18n("VM '%1' created.", newConfig.name()));
}

void MainWindow::editVM()
{
    editVmSettings();
}

void MainWindow::editVmSettings(const std::function<void(EditVmDialog &)> &prepare)
{
    // A busy VM cannot be reconfigured, but its specification is still worth
    // looking at, so open the dialog read-only instead of refusing.
    // Renaming or changing a frozen source would break its linked clones.
    const VmEntry *editEntry = veModel->entryByName(currentConfig.name());
    const bool frozen = editEntry && editEntry->isFrozen();
    const bool readOnly = frozen || veModel->isBusy(currentConfig.name());

    const QemuImgProcess::ImageInfo dInfo = diskInfoFor(currentConfig.diskPath());
    if (dInfo.isValid)
        currentConfig.setDiskSizeGb(qRound(dInfo.virtualSizeGb()));

    EditVmDialog dialog(EditVmDialog::Mode::Edit, this);

    dialog.setExistingVmNames(existingVmNames());
    // Templates may have changed on disk since the last dialog.
    m_imageDatabase.load();
    dialog.setImageDatabase(&m_imageDatabase);
    dialog.setNetworkManager(m_networkManager);
    dialog.setMacUsageInfo(veModel->macUsageInfo());
    dialog.setVmUuids(veModel->vmUuids());

    const QDir vmDirBefore = getVmDir(currentConfig.name());
    dialog.setVmDirectory(vmDirBefore.absolutePath(), CloudImageDeployer::hasNoCloudIso(vmDirBefore));
    dialog.setConfig(currentConfig);

    const QString editedVm = currentConfig.name();
    connect(&dialog, &EditVmDialog::encryptSystemDiskRequested, this, [this, editedVm, &dialog](QWidget *parent) {
        encryptSystemDisk(editedVm, &dialog, parent);
    });
    connect(&dialog, &EditVmDialog::compactDiskRequested, this, [this, editedVm](const QString &diskPath, QWidget *parent) {
        compactDisk(editedVm, diskPath, parent);
    });
    connect(&dialog, &EditVmDialog::expandDiskRequested, this, [this, editedVm, &dialog](const QString &diskPath, int sizeGb, QWidget *parent) {
        expandDisk(editedVm, diskPath, sizeGb, &dialog, parent);
    });
    connect(&dialog, &EditVmDialog::decryptSystemDiskRequested, this, [this, editedVm, &dialog](QWidget *parent) {
        decryptSystemDisk(editedVm, &dialog, parent);
    });
    connect(&dialog, &EditVmDialog::changeDiskPasswordRequested, this, [this, editedVm, &dialog](QWidget *parent) {
        changeDiskPassword(editedVm, &dialog, parent);
    });
    connect(&dialog, &EditVmDialog::storeDiskPasswordRequested, this, [this, editedVm, &dialog](QWidget *parent) {
        storeDiskPassword(editedVm, &dialog, parent);
    });
    connect(&dialog, &EditVmDialog::forgetDiskPasswordRequested, this, [this, editedVm, &dialog](QWidget *parent) {
        forgetDiskPassword(editedVm, &dialog, parent);
    });

    if (prepare)
        prepare(dialog);

    if (readOnly) {
        dialog.setReadOnly(true, frozen);
        dialog.exec();
        return;
    }

    if (dialog.exec() == QDialog::Accepted) {
        VMConfig newConfig = dialog.getResult();

        newConfig.ensureMacAddress(veModel->usedMacAddresses());

        const QString oldName = currentConfig.name();
        const QString newName = newConfig.name();

        // Rename?
        if (newName != oldName) {
            QDir baseDir = getVmBaseDir();
            const QString oldPath = baseDir.filePath(oldName);
            const QString newPath = baseDir.filePath(newName);

            if (!baseDir.rename(oldName, newName)) {
                KMessageBox::error(this,
                                   i18n("Could not rename VM folder from '%1' to '%2'.\n"
                                        "Check file permissions and try again.",
                                        oldName,
                                        newName),
                                   i18n("Rename Failed"));
                return;
            }

            m_runtimeManager->dropRuntime(oldName);

            QString oldDiskPath = newConfig.diskPath();
            if (oldDiskPath.contains(oldName)) {
                newConfig.setDiskPath(oldDiskPath.replace(oldPath, newPath));
            }

            KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
            // Assignments live in [FolderAssignments]; [Folders] only still
            // holds them in configs from before the migration.
            KConfigGroup assignGrp = config->group(u"FolderAssignments"_s);
            KConfigGroup legacyGrp = config->group(u"Folders"_s);
            QString folder = assignGrp.readEntry(oldName, {});
            if (folder.isEmpty())
                folder = legacyGrp.readEntry(oldName, {});
            assignGrp.deleteEntry(oldName);
            legacyGrp.deleteEntry(oldName);
            if (!folder.isEmpty())
                assignGrp.writeEntry(newName, folder);
            Utils::syncConfig(*config);
            // migrate per-VM viewer preferences to the new name
            if (config->group(u"ViewerState"_s).hasGroup(oldName)) {
                const ViewerDevicePrefs vp = loadViewerPrefs(oldName);
                const KConfigGroup oldViewerGroup = config->group(u"ViewerState"_s).group(oldName);
                const int placement = oldViewerGroup.readEntry(u"SecondaryPlacement"_s, int(MultiheadMouseMapping::SecondaryPlacement::Automatic));
                saveViewerPrefs(newName, vp);
                KConfigGroup newViewerGroup = config->group(u"ViewerState"_s).group(newName);
                newViewerGroup.writeEntry(u"SecondaryPlacement"_s, placement);
                newViewerGroup.writeEntry(u"SecondaryX"_s, oldViewerGroup.readEntry(u"SecondaryX"_s, 1920));
                newViewerGroup.writeEntry(u"SecondaryY"_s, oldViewerGroup.readEntry(u"SecondaryY"_s, 0));
                for (const QString &key : {u"DetectedSecondaryX"_s, u"DetectedSecondaryY"_s}) {
                    if (oldViewerGroup.hasKey(key))
                        newViewerGroup.writeEntry(key, oldViewerGroup.readEntry(key, 0));
                }
                // Windows of additional displays (Display2Geometry, ...)
                const QStringList oldKeys = oldViewerGroup.keyList();
                for (const QString &key : oldKeys) {
                    if (key.startsWith(u"Display"_s))
                        newViewerGroup.writeEntry(key, oldViewerGroup.readEntry(key, QString()));
                }
                Utils::syncConfig(*config);
                removeViewerPrefs(oldName);
            }
        }

        QString vmPath = getVmDir(newConfig.name()).absolutePath();

        if (newConfig.useUefi() && !QDir(vmPath).exists(KEMUConst::OvmfVarsFileName))
            requireUefiFirmware(vmPath, newConfig, this);

        // --- Additional disks ---
        const QDir vmDir(vmPath);
        QStringList diskErrors;

        for (const EditVmDialog::RemovedDisk &removed : dialog.removedDisks()) {
            const QString imagePath = vmDir.filePath(removed.fileName);
            if (removed.keepPath.isEmpty()) {
                if (!QFile::remove(imagePath))
                    diskErrors << i18n("Could not delete %1.", removed.fileName);
                continue;
            }

            auto *moveJob = KIO::file_move(QUrl::fromLocalFile(imagePath), QUrl::fromLocalFile(removed.keepPath), -1, KIO::Overwrite);
            connect(moveJob, &KJob::result, this, [this, removed](KJob *job) {
                if (job->error()) {
                    KMessageBox::error(this,
                                       i18n("Could not move %1 to %2:\n%3\n\nThe image is still in the folder of the virtual machine.",
                                            removed.fileName,
                                            removed.keepPath,
                                            job->errorString()),
                                       i18n("Remove Disk"));
                }
            });
        }

        QList<DiskImportJob::Item> diskImports;
        QList<DiskConfig> extraDisks = newConfig.extraDisks();

        for (const EditVmDialog::NewDisk &disk : dialog.newDisks()) {
            if (!disk.sourcePath.isEmpty()) {
                diskImports.append({disk.sourcePath, disk.disk});
                continue;
            }

            KProcess imgProcess;
            imgProcess.setOutputChannelMode(KProcess::SeparateChannels);
            imgProcess.setProgram(ExternalTools::instance().path(ExternalTools::QemuImg));
            imgProcess.setArguments({u"create"_s, u"-f"_s, u"qcow2"_s, vmDir.filePath(disk.disk.fileName), u"%1G"_s.arg(disk.sizeGb)});
            imgProcess.start();
            imgProcess.waitForFinished(10000);

            if (imgProcess.exitStatus() != KProcess::NormalExit || imgProcess.exitCode() != 0) {
                QFile::remove(vmDir.filePath(disk.disk.fileName));
                diskErrors << i18n("Could not create the disk image %1.", disk.disk.fileName);
                extraDisks.removeIf([&disk](const DiskConfig &d) {
                    return d.fileName == disk.disk.fileName;
                });
            }
        }
        newConfig.setExtraDisks(extraDisks);

        saveVmConfig(vmPath, newConfig);
        currentConfig = newConfig;
        // Name, icon or UUID may have changed.
        m_launcher->update(oldName, launcherEntry(newConfig));
        loadVmList();
        selectVmByName(newConfig.name());
        updateDetails();
        statusBar()->showMessage(i18n("VM '%1' updated.", newConfig.name()));

        if (!diskImports.isEmpty())
            importDisks(newConfig.name(), diskImports);

        if (!diskErrors.isEmpty())
            KMessageBox::error(this, diskErrors.join(u'\n'), i18n("Disks"));
    }
}

void MainWindow::importDisks(const QString &vmName, const QList<DiskImportJob::Item> &items)
{
    if (!requireTool(ExternalTools::QemuImg))
        return;

    auto *job = new DiskImportJob(vmName, getVmDir(vmName), items, this);

    if (jobTracker)
        jobTracker->registerJob(job);

    veModel->setVmState(vmName, VmEntry::State::Creating);

    connect(job, &KJob::finished, this, [this](KJob *kjob) {
        auto *importJob = qobject_cast<DiskImportJob *>(kjob);
        if (!importJob)
            return;

        const QString name = importJob->vmName();
        veModel->setVmState(name, VmEntry::State::Stopped);

        const QList<DiskConfig> imported = importJob->importedDisks();
        if (!imported.isEmpty()) {
            const QString vmPath = getVmDir(name).absolutePath();
            VMConfig config = loadVmConfig(vmPath);
            for (const DiskConfig &disk : imported)
                config.addExtraDisk(disk);
            saveVmConfig(vmPath, config);
            veModel->updateConfig(name, config);
            if (currentConfig.name() == name)
                currentConfig = config;
        }

        if (importJob->error() == KJob::KilledJobError) {
            statusBar()->showMessage(i18n("Operation cancelled."));
        } else if (importJob->error()) {
            statusBar()->showMessage(i18n("Disk import for VM '%1' failed.", name));
            KMessageBox::error(this, importJob->errorText(), i18n("Disk Import Failed"));
        } else {
            statusBar()->showMessage(i18np("Disk imported into VM '%2'.", "%1 disks imported into VM '%2'.", imported.size(), name));
        }

        if (currentConfig.name() == name)
            updateDetails();
        updateActionStates();
    });

    job->start();
    statusBar()->showMessage(i18n("Importing disk image into VM '%1'…", vmName));
    updateActionStates();
}

void MainWindow::deleteVM()
{
    if (currentConfig.name().isEmpty())
        return;
    if (veModel->isBusy(currentConfig.name()))
        return;

    if (const VmEntry *entry = veModel->entryByName(currentConfig.name()); entry && entry->isFrozen()) {
        KMessageBox::error(this, linkBlockReason(entry), i18nc("@title:window", "Cannot Delete VM"));
        return;
    }

    const auto answer = KMessageBox::questionTwoActions(this,
                                                        i18n("Delete VM '%1' and all associated files?", currentConfig.name()),
                                                        i18n("Delete VM"),
                                                        KGuiItem(i18n("Delete"), QStringLiteral("edit-delete")),
                                                        KStandardGuiItem::cancel());

    if (answer == KMessageBox::PrimaryAction) {
        const QString vmName = currentConfig.name();
        const QString vmPath = getVmDir(vmName).absolutePath();
        const QString linkTarget = QFileInfo(vmPath).symLinkTarget();
        // Told once the cleanup below is done.
        const VmStorePaths::Removal removal = removeVmDir(vmName);
        switch (removal) {
        case VmStorePaths::Removal::Removed:
            break;
        case VmStorePaths::Removal::LinkRemoved:
            QTimer::singleShot(0, this, [this, vmName, linkTarget]() {
                KMessageBox::information(
                    this,
                    i18n("The folder of '%1' was a link to %2. Only the link has been removed; the files in %2 are still there.", vmName, linkTarget),
                    i18n("Delete VM"));
            });
            break;
        case VmStorePaths::Removal::Incomplete:
            QTimer::singleShot(0, this, [this, vmPath]() {
                KMessageBox::error(this, i18n("Not everything in %1 could be deleted. Please remove what is left by hand.", vmPath), i18n("Delete VM"));
            });
            break;
        case VmStorePaths::Removal::Refused:
            return;
        }

        // The password is of no use without the disks, unless they were kept.
        if (currentConfig.isEncrypted() && removal != VmStorePaths::Removal::LinkRemoved)
            m_diskKeyStore->removeKey(currentConfig.diskKeyId());

        removeViewerPrefs(currentConfig.name());
        m_launcher->remove(currentConfig.name());
        m_runtimeManager->dropRuntime(currentConfig.name());

        // The log file went with the directory above; close the window before
        // it starts polling a path that no longer exists.
        if (auto logWindow = m_deploymentLogWindows.take(currentConfig.name()))
            logWindow->close();

        currentConfig = VMConfig();
        loadVmList();
        onVmSelectionChanged();
        statusBar()->showMessage(i18n("VM deleted."));
    }
}

void MainWindow::cloneVM()
{
    const QString srcName = currentConfig.name();
    if (srcName.isEmpty())
        return;

    if (veModel->isBusy(srcName)) {
        KMessageBox::error(this, i18n("The VM '%1' is currently busy.", srcName), i18n("Busy"));
        return;
    }
    QString suggestion = srcName + u"_clone"_s;
    int suffix = 1;
    while (getVmBaseDir().exists(suggestion))
        suggestion = u"%1_clone%2"_s.arg(srcName).arg(++suffix);

    const VmEntry *srcEntry = veModel->entryByName(srcName);

    const QPointer<CloneVmDialog> dialog = new CloneVmDialog(srcName, suggestion, this);
    dialog->setLinkedCloneBlocker(linkedCloneBlockReason(srcEntry));
    const bool accepted = dialog->exec() == QDialog::Accepted;
    if (!dialog)
        return;
    const QString cloneName = dialog->cloneName();
    const bool linked = dialog->isLinkedClone();
    delete dialog;

    if (!accepted || cloneName.isEmpty())
        return;

    // The source may have changed while the dialog was open.
    srcEntry = veModel->entryByName(srcName);
    if (!srcEntry || veModel->isBusy(srcName) || (linked && !linkedCloneBlockReason(srcEntry).isEmpty())) {
        KMessageBox::error(this, i18n("The VM '%1' cannot be cloned right now.", srcName), i18n("Clone VM"));
        return;
    }
    const QUuid srcUuid = srcEntry->config.uuid();

    QString nameError;
    if (!VMConfig::isValidVmName(cloneName, &nameError)) {
        KMessageBox::error(this, nameError, i18n("Invalid Name"));
        return;
    }

    if (existingVmNames().contains(cloneName)) {
        KMessageBox::error(this, i18n("A VM named '%1' already exists.", cloneName), i18n("Error"));
        return;
    }

    const QDir baseDir = getVmBaseDir();
    // Not a VM, but in the way: the clone needs a folder of its own.
    if (baseDir.exists(cloneName)) {
        KMessageBox::error(this, i18n("The storage location for virtual machines already contains '%1'.", cloneName), i18n("Clone VM"));
        return;
    }
    const QString srcPath = baseDir.filePath(srcName);
    const QString dstPath = baseDir.filePath(cloneName);

    // The encrypted system disk is copied with its password.
    if (srcEntry->config.isEncrypted()) {
        requestDiskKey(srcName,
                       i18n("Enter the password of the system disk of '%1' to clone it.", srcName),
                       [this, srcName, srcUuid, srcPath, dstPath, cloneName, linked](std::optional<QByteArray> key) {
                           if (key && !veModel->isBusy(srcName) && !QFileInfo::exists(dstPath))
                               startClone(srcName, srcUuid, srcPath, dstPath, linked, *key);
                       });
        return;
    }
    startClone(srcName, srcUuid, srcPath, dstPath, linked, {});
}

void MainWindow::startClone(const QString &srcName,
                            const QUuid &srcUuid,
                            const QString &srcPath,
                            const QString &dstPath,
                            bool linked,
                            const QByteArray &diskKey)
{
    const QString cloneName = QDir(dstPath).dirName();
    const VMConfig srcConfig = loadVmConfig(srcPath);
    auto *job = new CloneJob(srcName, srcPath, dstPath, srcConfig.diskFileNames(), this);
    job->setLinked(linked);
    if (!diskKey.isEmpty())
        job->setDiskKey(srcConfig.diskFileNames().value(0), diskKey);
    const QString srcKeyId = srcConfig.diskKeyId();

    if (jobTracker)
        jobTracker->registerJob(job);

    veModel->setVmState(srcName, VmEntry::State::Cloning);

    connect(job, &CloneJob::finished, this, [this, srcName, srcUuid, cloneName, dstPath, srcKeyId, diskKey](KJob *kjob) {
        auto *cloneJob = qobject_cast<CloneJob *>(kjob);
        if (!cloneJob)
            return;

        veModel->setVmState(srcName, VmEntry::State::Stopped);

        if (cloneJob->error()) {
            const QString message = i18n("Cloning of VM '%1' failed: %2", srcName, cloneJob->errorText());
            statusBar()->showMessage(message);
            // A wrong password asks for the right one; anything else is news.
            if (!handleWrongDiskPassword(srcName, cloneJob->errorText().toUtf8()))
                notifyEvent(u"taskFailed"_s, srcName, message, true);
        } else {
            // collect used macs to exclude random generation matches
            const QStringList usedMacs = veModel->usedMacAddresses();

            VMConfig cloneConfig = loadVmConfig(dstPath);
            cloneConfig.setName(cloneName);
            cloneConfig.setDiskPath(dstPath + u"/disk.qcow2"_s);
            cloneConfig.setDeployState(VMConfig::DeployState::Complete);
            // A full clone of a linked clone has its own copy of every disk.
            if (cloneJob->isLinked())
                cloneConfig.setLinkedSource(srcName, srcUuid);
            else
                cloneConfig.clearLinkedSource();

            if (SettingsDialog::cloneRegenerateMac()) {
                if (!cloneConfig.macAddress().isEmpty()) {
                    auto answer = KMessageBox::questionTwoActions(this,
                                                                  i18n("The source VM has an explicit MAC address (%1).\n\n"
                                                                       "Using the same MAC on two VMs causes network "
                                                                       "conflicts. Would you like to enter a new MAC "
                                                                       "address, or clear it so QEMU generates a "
                                                                       "random one?",
                                                                       cloneConfig.macAddress()),
                                                                  i18n("MAC Address"),
                                                                  KGuiItem(i18n("Enter New MAC…"), u"document-edit"_s),
                                                                  KGuiItem(i18n("Generate Random"), u"roll"_s));

                    if (answer == KMessageBox::PrimaryAction) {
                        bool macOk = false;
                        const QString newMac =
                            QInputDialog::getText(this, i18n("New MAC Address"), i18n("MAC address (e.g. 52:54:00:11:22:33):"), QLineEdit::Normal, {}, &macOk)
                                .trimmed();
                        // An invalid or already used address falls back to a
                        // generated one; a duplicate would break the network.
                        const bool usable = macOk && Utils::isValidMacAddress(newMac) && !usedMacs.contains(newMac, Qt::CaseInsensitive);
                        cloneConfig.setMacAddress(usable ? newMac : Utils::generateRandomMac(usedMacs));
                    } else {
                        cloneConfig.setMacAddress(Utils::generateRandomMac(usedMacs));
                    }
                } else {
                    cloneConfig.setMacAddress(Utils::generateRandomMac(usedMacs));
                }
            } else if (usedMacs.contains(cloneConfig.macAddress(), Qt::CaseInsensitive)) {
                // The source VM keeps its MAC, so the clone cannot have it.
                cloneConfig.setMacAddress(Utils::generateRandomMac(usedMacs));
            }

            // A clone is a machine of its own. Legacy VMs without a UUID stay
            // that way.
            if (!cloneConfig.uuid().isNull())
                cloneConfig.regenerateUuid(veModel->vmUuids().values());

            // Its own KWallet entry, so a later password change of one VM
            // leaves the other alone.
            if (cloneConfig.isEncrypted()) {
                cloneConfig.setDiskKeyId(QUuid::createUuid().toString(QUuid::WithoutBraces));
                if (DiskKeyStore::hasKey(srcKeyId))
                    storeDiskKeyInWallet(cloneName, cloneConfig.diskKeyId(), QString::fromUtf8(diskKey), this);
            }

            saveVmConfig(dstPath, cloneConfig);
            loadVmList();
            selectVmByName(cloneName);
            const QString message =
                cloneJob->isLinked() ? i18n("Linked clone '%2' of VM '%1' created.", srcName, cloneName) : i18n("VM '%1' cloned as '%2'.", srcName, cloneName);
            statusBar()->showMessage(message);
            notifyEvent(u"taskFinished"_s, cloneName, message);
        }

        if (currentConfig.name() == srcName)
            updateDetails();
        updateActionStates();

        cloneJob->deleteLater();
    });

    job->start();

    statusBar()->showMessage(i18n("Cloning VM '%1'…", srcName));
    updateActionStates();
    updateDetails();
}

void MainWindow::makeIndependent()
{
    const QString vmName = currentConfig.name();
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || !entry->config.isLinkedClone() || veModel->isBusy(vmName))
        return;

    if (entry->linkedSourceMissing) {
        KMessageBox::error(this, linkBlockReason(entry), i18nc("@title:window", "Make Independent"));
        return;
    }

    if (!requireTool(ExternalTools::QemuImg))
        return;

    const QDir vmDir = getVmDir(vmName);
    const QString sourceName = entry->config.linkedSourceName();
    const QStringList diskPaths = entry->config.diskPaths(vmDir);

    qint64 sharedBytes = 0;
    for (const QString &fileName : entry->config.diskFileNames())
        sharedBytes += QFileInfo(vmDir, LinkedClones::backingReference(sourceName, fileName)).size();

    QString question = i18n(
        "Copy the disk data that '%1' shares with '%2' into its own disks?\n\n"
        "This takes up to %3 of additional space. Afterwards '%1' no longer depends on '%2'.",
        vmName,
        sourceName,
        QLocale::system().formattedDataSize(sharedBytes));
    // qemu-img convert writes the current state only.
    const QStringList snapshots = SnapshotManager().snapshotNames(diskPaths);
    const KGuiItem makeIndependentItem(i18n("Make Independent"), u"remove-link"_s);

    KMessageBox::ButtonCode answer;
    if (snapshots.isEmpty()) {
        answer = KMessageBox::questionTwoActions(this, question, i18nc("@title:window", "Make Independent"), makeIndependentItem, KStandardGuiItem::cancel());
    } else {
        question +=
            u"\n\n"_s + i18np("Its snapshot (%2) will be deleted.", "Its %1 snapshots (%2) will be deleted.", snapshots.size(), snapshots.join(u", "_s));
        answer = KMessageBox::warningTwoActions(this, question, i18nc("@title:window", "Make Independent"), makeIndependentItem, KStandardGuiItem::cancel());
    }
    if (answer != KMessageBox::PrimaryAction || veModel->isBusy(vmName))
        return;

    auto *job = new ShrinkJob(vmName, diskPaths, this);
    job->setFlatten(true);

    if (jobTracker)
        jobTracker->registerJob(job);

    veModel->setVmState(vmName, VmEntry::State::Flattening);

    connect(job, &ShrinkJob::finished, this, [this](KJob *kjob) {
        auto *flattenJob = qobject_cast<ShrinkJob *>(kjob);
        if (!flattenJob)
            return;

        const QString name = flattenJob->vmName();
        veModel->setVmState(name, VmEntry::State::Stopped);

        if (flattenJob->error() == KJob::KilledJobError) {
            statusBar()->showMessage(i18n("Operation cancelled."));
        } else if (flattenJob->error()) {
            // Disks done so far stand alone already; the link stays until all are.
            statusBar()->showMessage(i18n("Making VM '%1' independent failed.", name));
            notifyEvent(u"taskFailed"_s, name, i18n("Failed to make VM '%1' independent:\n%2", name, flattenJob->errorText()), true);
        } else {
            const QString vmPath = getVmDir(name).absolutePath();
            VMConfig config = loadVmConfig(vmPath);
            const QString sourceName = config.linkedSourceName();
            config.clearLinkedSource();
            saveVmConfig(vmPath, config);
            veModel->updateConfig(name, config);
            if (currentConfig.name() == name)
                currentConfig = config;

            const VmEntry *source = veModel->entryByName(sourceName);
            const QString message = source && !source->isFrozen() ? i18n("VM '%1' is independent now; '%2' is no longer frozen.", name, sourceName)
                                                                  : i18n("VM '%1' is independent now.", name);
            statusBar()->showMessage(message);
            notifyEvent(u"madeIndependent"_s, name, message);
        }

        if (currentConfig.name() == name)
            updateDetails();
        updateActionStates();

        flattenJob->deleteLater();
    });

    job->start();

    statusBar()->showMessage(i18n("Making VM '%1' independent…", vmName));
    updateActionStates();
    updateDetails();
}

void MainWindow::createFolder()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, i18n("New Folder"), i18n("Folder name:"), QLineEdit::Normal, {}, &ok);
    if (!ok || name.trimmed().isEmpty())
        return;

    if (veModel->folderNames().contains(name.trimmed(), Qt::CaseInsensitive)) {
        KMessageBox::error(this, i18n("A folder named \"%1\" already exists.", name.trimmed()), i18nc("@title:window", "Cannot Create Folder"));
        return;
    }

    const QModelIndex idx = veModel->createFolder(name.trimmed());
    if (idx.isValid()) {
        veTreeView->expand(idx);
        saveFolderStructure();
    }
}

void MainWindow::deleteFolder()
{
    const QModelIndex idx = veTreeView->currentIndex();
    if (veModel->removeFolder(idx))
        saveFolderStructure();
    else
        KMessageBox::error(this, i18n("The folder is not empty. Move all VMs out first."), i18n("Cannot Delete Folder"));
}

void MainWindow::renameFolder()
{
    const QModelIndex idx = veTreeView->currentIndex();
    if (!idx.isValid() || idx.data(VirtualEnvironmentModel::ItemTypeRole).toInt() != VirtualEnvironmentModel::Folder)
        return;

    bool ok = false;
    const QString newName = QInputDialog::getText(this, i18n("Rename Folder"), i18n("New name:"), QLineEdit::Normal, idx.data(Qt::DisplayRole).toString(), &ok);
    if (ok && !newName.trimmed().isEmpty()) {
        if (!veModel->renameFolder(idx, newName.trimmed())) {
            KMessageBox::error(this, i18n("A folder named \"%1\" already exists.", newName.trimmed()), i18nc("@title:window", "Cannot Rename Folder"));
            return;
        }
        saveFolderStructure();
    }
}

void MainWindow::selectVmByName(const QString &vmName)
{
    const QModelIndex idx = veModel->indexForVm(vmName);
    if (!idx.isValid())
        return;
    const QModelIndex parentIdx = idx.parent();
    if (parentIdx.isValid())
        veTreeView->expand(parentIdx);
    veTreeView->setCurrentIndex(idx);
}

QString MainWindow::selectedVmName() const
{
    const QModelIndex idx = veTreeView->currentIndex();
    if (!idx.isValid())
        return {};
    if (idx.data(VirtualEnvironmentModel::ItemTypeRole).toInt() != VirtualEnvironmentModel::Vm)
        return {};
    return idx.data(VirtualEnvironmentModel::VmNameRole).toString();
}

bool MainWindow::isCurrentItemFolder() const
{
    const QModelIndex idx = veTreeView->currentIndex();
    if (!idx.isValid())
        return false;
    return idx.data(VirtualEnvironmentModel::ItemTypeRole).toInt() == VirtualEnvironmentModel::Folder;
}

QMap<QString, QString> MainWindow::loadFolderAssignments() const
{
    QMap<QString, QString> map;

    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup grp = config->group(u"FolderAssignments"_s);

    const QStringList keys = grp.keyList();
    for (const QString &key : keys)
        map.insert(key, grp.readEntry(key, QString()));

    if (!map.isEmpty())
        return map;

    // Legacy layout: assignments sat next to "collapsed" and "order" in
    // [Folders], so "collapsed" was read as a VM and its value became a folder.
    const KConfigGroup legacy = config->group(u"Folders"_s);
    const QStringList legacyKeys = legacy.keyList();
    for (const QString &key : legacyKeys) {
        if (key == u"order"_s || key == u"collapsed"_s || key == u"list"_s)
            continue;
        map.insert(key, legacy.readEntry(key, QString()));
    }
    return map;
}

QStringList MainWindow::loadFolderNames() const
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    return config->group(u"Folders"_s).readEntry(u"list"_s, QStringList());
}

ViewerDevicePrefs MainWindow::loadViewerPrefs(const QString &vmName) const
{
    ViewerDevicePrefs prefs;

    const KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    const KConfigGroup grp = config->group(u"ViewerState"_s).group(vmName);

    prefs.audioOut = grp.readEntry(u"AudioOut"_s, prefs.audioOut);
    prefs.audioIn = grp.readEntry(u"AudioIn"_s, prefs.audioIn);
    prefs.clipboard = clipboardDirFromString(grp.readEntry(u"Clipboard"_s, clipboardDirToString(prefs.clipboard)));
    prefs.clipboardFilterPasswords = grp.readEntry(u"ClipboardFilterPasswords"_s, prefs.clipboardFilterPasswords);
    prefs.clipboardPrimary = grp.readEntry(u"ClipboardPrimary"_s, prefs.clipboardPrimary);
    prefs.clipboardFiles = grp.readEntry(u"ClipboardFiles"_s, prefs.clipboardFiles);
    prefs.clipboardFilesLimitMiB = qBound(1, grp.readEntry(u"ClipboardFilesLimitMiB"_s, prefs.clipboardFilesLimitMiB), 1024 * 1024);
    prefs.networkLinkUp = grp.readEntry(u"NetworkLinkUp"_s, prefs.networkLinkUp);
    prefs.resizeGuest = grp.readEntry(u"ResizeGuest"_s, prefs.resizeGuest);
    prefs.windowSize = grp.readEntry(u"WindowSize"_s, prefs.windowSize);
    prefs.windowMaximized = grp.readEntry(u"WindowMaximized"_s, prefs.windowMaximized);
    return prefs;
}

void MainWindow::saveViewerPrefs(const QString &vmName, const ViewerDevicePrefs &prefs) const
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    KConfigGroup grp = config->group(u"ViewerState"_s).group(vmName);

    grp.writeEntry(u"AudioOut"_s, prefs.audioOut);
    grp.writeEntry(u"AudioIn"_s, prefs.audioIn);
    grp.writeEntry(u"Clipboard"_s, clipboardDirToString(prefs.clipboard));
    grp.writeEntry(u"ClipboardFilterPasswords"_s, prefs.clipboardFilterPasswords);
    grp.writeEntry(u"ClipboardPrimary"_s, prefs.clipboardPrimary);
    grp.writeEntry(u"ClipboardFiles"_s, prefs.clipboardFiles);
    grp.writeEntry(u"ClipboardFilesLimitMiB"_s, prefs.clipboardFilesLimitMiB);
    grp.writeEntry(u"NetworkLinkUp"_s, prefs.networkLinkUp);
    grp.writeEntry(u"ResizeGuest"_s, prefs.resizeGuest);
    grp.writeEntry(u"WindowSize"_s, prefs.windowSize);
    grp.writeEntry(u"WindowMaximized"_s, prefs.windowMaximized);

    Utils::syncConfig(*config);
}

// One choice for the viewer windows of all VMs.
bool MainWindow::viewerStatusBarShown() const
{
    return KSharedConfig::openConfig(u"kemurc"_s)->group(u"ViewerState"_s).readEntry(u"ShowStatusBar"_s, true);
}

// Separate from the main viewer windows, whose bar carries the VM controls.
bool MainWindow::subDisplayStatusBarShown() const
{
    return KSharedConfig::openConfig(u"kemurc"_s)->group(u"ViewerState"_s).readEntry(u"ShowSubDisplayStatusBar"_s, true);
}

void MainWindow::setSubDisplayStatusBarShown(bool shown)
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    config->group(u"ViewerState"_s).writeEntry(u"ShowSubDisplayStatusBar"_s, shown);
    Utils::syncConfig(*config);
    const QStringList vmNames = m_runtimeManager->vmNamesWithViewer();
    for (const QString &vmName : vmNames) {
        const auto *rt = m_runtimeManager->runtime(vmName);
        if (!rt || !rt->viewer)
            continue;
        for (const auto &subDisplay : std::as_const(rt->viewer->subDisplays)) {
            if (subDisplay.window)
                subDisplay.window->setStatusBarShown(shown);
        }
    }
}

void MainWindow::setViewerStatusBarShown(bool shown)
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    config->group(u"ViewerState"_s).writeEntry(u"ShowStatusBar"_s, shown);
    Utils::syncConfig(*config);
    const QList<DbusViewerWindow *> windows = m_runtimeManager->viewerWindows();
    for (DbusViewerWindow *window : windows)
        window->setStatusBarShown(shown);
}

void MainWindow::removeViewerPrefs(const QString &vmName) const
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    KConfigGroup grp = config->group(u"ViewerState"_s);
    grp.deleteGroup(vmName);
    Utils::syncConfig(*config);
}

void MainWindow::saveFolderStructure() const
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(u"kemurc"_s);
    KConfigGroup assignGrp = config->group(u"FolderAssignments"_s);

    for (const QString &key : assignGrp.keyList())
        assignGrp.deleteEntry(key);

    const QMap<QString, QString> assignments = veModel->folderAssignments();
    for (auto it = assignments.cbegin(); it != assignments.cend(); ++it)
        assignGrp.writeEntry(it.key(), it.value());

    KConfigGroup grp = config->group(u"Folders"_s);

    // Sweep out legacy assignment keys on the first save after the migration.
    for (const QString &key : grp.keyList()) {
        if (key != u"collapsed"_s && key != u"list"_s)
            grp.deleteEntry(key);
    }

    // The list is the only record of a folder that holds no VM.
    const QStringList folders = veModel->folderNames();
    grp.writeEntry(u"list"_s, folders);

    QStringList collapsedFolders;
    for (const QString &name : folders) {
        const QModelIndex idx = veModel->indexForFolder(name);
        if (idx.isValid() && !veTreeView->isExpanded(idx))
            collapsedFolders << name;
    }
    grp.writeEntry(u"collapsed"_s, collapsedFolders);

    Utils::syncConfig(*config);
}

bool MainWindow::handleWrongDiskPassword(const QString &vmName, const QByteArray &stderrTail)
{
    // A stored password that no longer fits would fail every start.
    const VmEntry *entry = veModel->entryByName(vmName);
    if (entry && entry->config.isEncrypted() && DiskEncryption::isWrongPasswordError(QString::fromUtf8(stderrTail))) {
        const QString keyId = entry->config.diskKeyId();
        if (DiskKeyStore::hasKey(keyId)) {
            const auto answer = KMessageBox::questionTwoActions(dialogParentFor(vmName),
                                                                i18n("The password stored in KWallet does not open the system disk of '%1'.\n\n"
                                                                     "Remove it, so that KEMU asks for the password at the next start?",
                                                                     vmName),
                                                                i18nc("@title:window", "Wrong Disk Password"),
                                                                KGuiItem(i18n("Remove from KWallet"), u"edit-delete"_s),
                                                                KStandardGuiItem::cancel());
            if (answer == KMessageBox::PrimaryAction)
                m_diskKeyStore->removeKey(keyId, [this](bool) {
                    updateDetails();
                });
        } else {
            KMessageBox::error(dialogParentFor(vmName),
                               i18n("The password does not open the system disk of '%1'.", vmName),
                               i18nc("@title:window", "Wrong Disk Password"));
        }
        return true;
    }
    return false;
}

void MainWindow::showQemuFailureDialog(const QString &vmName, bool startupFailed, int exitCode, KProcess::ExitStatus exitStatus, const QByteArray &stderrTail)
{
    if (handleWrongDiskPassword(vmName, stderrTail))
        return;

    const QString title = startupFailed ? i18nc("@title:window", "Failed to Start VM") : i18nc("@title:window", "VM Terminated Unexpectedly");

    QString summary;
    if (startupFailed) {
        summary = i18n("QEMU failed to start the virtual machine '%1'.", vmName);
    } else if (exitStatus == KProcess::CrashExit) {
        summary = i18n("QEMU for VM '%1' was terminated by a signal.", vmName);
    } else {
        summary = i18n("QEMU for VM '%1' exited with code %2.", vmName, exitCode);
    }

    if (exitStatus == KProcess::CrashExit && exitCode == SIGSYS) {
        summary += u' '
            + i18n("It was stopped by a seccomp sandbox because it tried to start another program or change its privileges. "
                   "Turn off \"Confine QEMU with its seccomp sandbox\" in the settings, or, if the VM's extra arguments carry "
                   "their own -sandbox option, widen it there.");
    }

    QDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.resize(650, 450);

    auto *mainLayout = new QVBoxLayout(&dialog);

    auto *headerLayout = new QHBoxLayout();

    auto *iconLabel = new QLabel(&dialog);
    QIcon errorIcon = QIcon::fromTheme(QStringLiteral("dialog-error"), dialog.style()->standardIcon(QStyle::SP_MessageBoxCritical));
    iconLabel->setPixmap(errorIcon.pixmap(64, 64));
    headerLayout->addWidget(iconLabel, 0, Qt::AlignTop);

    auto *summaryLabel = new QLabel(summary, &dialog);
    summaryLabel->setWordWrap(true);
    summaryLabel->setTextFormat(Qt::PlainText);
    headerLayout->addWidget(summaryLabel, 1);

    mainLayout->addLayout(headerLayout);

    const QString stderrText = QString::fromUtf8(stderrTail).trimmed();
    if (!stderrText.isEmpty()) {
        mainLayout->addSpacing(10);

        auto *textEdit = new QPlainTextEdit(&dialog);
        textEdit->setPlainText(stderrText);
        textEdit->setReadOnly(true);

        textEdit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

        QPalette themePalette = textEdit->palette();
        themePalette.setColor(QPalette::Base, themePalette.color(QPalette::AlternateBase));
        textEdit->setPalette(themePalette);

        mainLayout->addWidget(textEdit);

        auto *copyBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy")), i18n("Copy Log"), &dialog);
        copyBtn->setToolTip(i18n("Copy the diagnostic output to the clipboard"));

        QObject::connect(copyBtn, &QPushButton::clicked, [stderrText]() {
            if (QClipboard *clipboard = QGuiApplication::clipboard()) {
                clipboard->setText(stderrText);
            }
        });

        auto *buttonLayout = new QHBoxLayout();
        buttonLayout->addStretch();
        buttonLayout->addWidget(copyBtn);
        mainLayout->addLayout(buttonLayout);

    } else {
        mainLayout->addSpacing(10);
        auto *emptyLogLabel = new QLabel(i18n("<i>(No diagnostic output captured.)</i>"), &dialog);
        emptyLogLabel->setTextFormat(Qt::RichText);
        mainLayout->addWidget(emptyLogLabel);
    }

    // Standard OK-Button
    auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    QObject::connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    mainLayout->addWidget(buttonBox);

    dialog.exec();
}

void MainWindow::startDeployment(const QString &vmName)
{
    VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->state != VmEntry::State::Deploying)
        return;

    // The config may have been touched between VM creation and start (e.g.
    // CloudImageDeployer rewrote the disk path). Reload it and let the
    // model emit a refresh so the details view stays in sync.
    const QString vmPath = getVmDir(vmName).absolutePath();
    const VMConfig config = loadVmConfig(vmPath);
    veModel->updateConfig(vmName, config);

    if (!config.isEncrypted()) {
        continueDeployment(vmName, {});
        return;
    }

    requestDiskKey(vmName,
                   i18n("The system disk of '%1' is encrypted. Enter the password to install it.", vmName),
                   [this, vmName](std::optional<QByteArray> key) {
                       if (!key) {
                           abortDeployment(vmName, false);
                           return;
                       }
                       continueDeployment(vmName, *key);
                   });
}

void MainWindow::continueDeployment(const QString &vmName, const QByteArray &diskKey)
{
    VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->state != VmEntry::State::Deploying)
        return;

    const QString vmPath = getVmDir(vmName).absolutePath();
    const VMConfig config = entry->config;

    // Reset failure-handling state from any previous attempt of this VM.
    m_runtimeManager->runtimeFor(vmName).resetRunState();

    // Pre-flight: bail out before starting helpers if QEMU is missing,
    // so we don't leave half-set-up helpers running.
    if (!requireTool(ExternalTools::QemuSystem)) {
        abortDeployment(vmName, false);
        return;
    }
    if (config.useUefi() && !requireUefiFirmware(vmPath, config, this)) {
        abortDeployment(vmName, false);
        return;
    }

    // --- Helper chain ---
    auto *chain = new StartupChain(this);

    if (config.useTpm()) {
        chain->then([this, vmName, diskKey](auto done) {
            m_runtimeManager->startSwtpmAsync(vmName, diskKey, reportingDone(vmName, std::move(done)));
        });
    }
    if (!config.sharedPath().isEmpty() && config.osFamily() == VMSpecs::OsFamily::Windows) {
        chain->then([this, vmName](auto done) {
            m_runtimeManager->startVirtiofsdAsync(vmName, reportingDone(vmName, std::move(done)));
        });
    }

    // Network setup is synchronous: the switch and the user-mode stack run
    // in-process and hand out their descriptor immediately.
    int resolvedNetworkFd = -1;
    if (config.networkCard() != VMSpecs::NetworkCard::None) {
        if (config.networkMode() == VMSpecs::NetworkMode::VirtualNetwork) {
            QString reason;
            resolvedNetworkFd = m_runtimeManager->ensureNetworkRunning(config.virtualNetworkName(),
                                                                       vmName,
                                                                       config.effectiveDnsHostname(),
                                                                       Utils::macAddressToBytes(config.macAddress()),
                                                                       &reason);
            if (resolvedNetworkFd < 0) {
                if (!reason.isEmpty())
                    KMessageBox::error(dialogParentFor(vmName), reason, i18nc("@title:window", "Network Error"));
                delete chain;
                abortDeployment(vmName, false);
                return;
            }
        } else {
            QString reason;
            if (!m_runtimeManager->ensureUserModeNetwork(config, &reason)) {
                if (!reason.isEmpty())
                    KMessageBox::error(dialogParentFor(vmName), reason, i18nc("@title:window", "Network Error"));
                delete chain;
                abortDeployment(vmName, false);
                return;
            }
        }
    }

    // Headless is a cloud-init concept: the guest configures itself and signals
    // completion by shutting down. An installer ISO needs a viewer.
    const bool unattended = isUnattendedDeployment(vmName);
    const bool headless = unattended;

    chain->run([this, vmName, headless, unattended, resolvedNetworkFd, diskKey](bool ok) {
        if (!ok) {
            m_runtimeManager->tearDown(vmName);
            return;
        }

        VmRuntimeManager::LaunchRequest req;
        req.vmName = vmName;
        req.headless = headless;
        req.networkFd = resolvedNetworkFd;
        req.deployment = true;
        req.unattendedDeployment = unattended;
        req.diskKey = diskKey;
        m_runtimeManager->launch(req);
    });
}

void MainWindow::finalizeDeployment(const QString &vmName)
{
    if (auto *rt = m_runtimeManager->runtime(vmName))
        rt->deployment.reset();

    const QString vmPath = getVmDir(vmName).absolutePath();
    const QDir vmDir(vmPath);

    CloudImageDeployer::removeNoCloudIso(vmDir);

    VMConfig config = loadVmConfig(vmPath);
    config.setBootFromIso(false);
    config.clearISOPath();
    config.setDeployState(VMConfig::DeployState::Complete);
    saveVmConfig(vmPath, config);

    veModel->updateConfig(vmName, config);

    if (selectedVmName() == vmName) {
        currentConfig = config;
        updateDetails();
    }

    statusBar()->showMessage(i18n("Deployment of '%1' complete. VM is ready.", vmName));
    notifyEvent(u"deploymentFinished"_s, vmName, i18n("The deployment is complete. The virtual machine is ready."));
}

void MainWindow::confirmDeploymentAbort(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry)
        return;

    const bool canShutdown = entry->qmpClient && entry->qmpClient->isConnected();

    switch (DeploymentAbortDialog::ask(vmName, canShutdown, dialogParentFor(vmName))) {
    case DeploymentAbortDialog::Choice::ShutdownAndKeep:
        shutdownDeployment(vmName);
        break;
    case DeploymentAbortDialog::Choice::PowerOffAndKeep:
        abortDeployment(vmName, false);
        break;
    case DeploymentAbortDialog::Choice::PowerOffAndDelete:
        abortDeployment(vmName, true);
        break;
    case DeploymentAbortDialog::Choice::Cancel:
        break;
    }
}

QString MainWindow::requestGuestShutdown(const QString &vmName, QMPClient *client)
{
    // The agent does not depend on the guest reacting to ACPI; it does not
    // answer on success, though.
    const VmRuntimeInfo *rt = m_runtimeManager->runtime(vmName);
    if (rt && rt->guestAgent && rt->guestAgent->sendCommandNoReply(u"guest-shutdown"_s, {{u"mode"_s, u"powerdown"_s}}))
        return {};

    const QMPResult result = client->sendCommandSync(u"system_powerdown"_s);
    return result.success ? QString() : result.errorMessage;
}

void MainWindow::shutdownDeployment(const QString &vmName)
{
    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry || entry->state != VmEntry::State::Deploying)
        return;

    const QPointer<QMPClient> client = entry->qmpClient;
    if (!client || !client->isConnected())
        return;

    // Registered before the guest powers off: a regular exit would otherwise
    // be taken for a completed deployment.
    const bool registered = !m_pendingDeploymentAbort.contains(vmName);
    if (registered)
        m_pendingDeploymentAbort.insert(vmName, false);
    m_runtimeManager->runtimeFor(vmName).userInitiatedShutdown = true;

    if (const QString error = requestGuestShutdown(vmName, client); !error.isEmpty()) {
        if (registered)
            m_pendingDeploymentAbort.remove(vmName);
        if (auto *rt = m_runtimeManager->runtime(vmName))
            rt->userInitiatedShutdown = false;
        KMessageBox::error(dialogParentFor(vmName), error, i18n("Shutdown Failed"));
        return;
    }

    statusBar()->showMessage(i18n("Shutting down '%1'. The deployment is cancelled once the guest has powered off.", vmName));
}

void MainWindow::abortDeployment(const QString &vmName, bool deleteVm)
{
    // Reentrancy guard: killing QEMU makes onVmExited() call back into the
    // abort, and onVmExited() may itself ask for an abort on an abnormal exit.
    // A clean shutdown may still be waiting for the guest, though; a power-off
    // requested meanwhile takes over.
    if (m_pendingDeploymentAbort.contains(vmName)) {
        if (deleteVm)
            m_pendingDeploymentAbort[vmName] = true;
        const VmEntry *pending = veModel->entryByName(vmName);
        if (pending && pending->qemuProcess && pending->qemuProcess->state() == KProcess::Running) {
            stopDbusViewer(vmName);
            pending->qemuProcess->kill();
        }
        return;
    }

    if (auto *rt = m_runtimeManager->runtime(vmName))
        rt->deployment.reset();

    const VmEntry *entry = veModel->entryByName(vmName);
    if (!entry) {
        finishDeploymentAbort(vmName, deleteVm);
        return;
    }

    // Close the viewer before the guest disappears underneath it.
    stopDbusViewer(vmName);

    // Own reference: the model nulls entry->qemuProcess as soon as the exit
    // path runs, and `entry` itself points into the model's QVector, which
    // loadVmList() reallocates.
    const QPointer<KProcess> process = entry->qemuProcess;

    if (!process || process->state() != KProcess::Running) {
        // Nothing to kill: either the pre-flight checks failed before QEMU was
        // launched, or QEMU has already exited and onQemuExit() has cleaned up.
        if (entry->state != VmEntry::State::Stopped)
            m_runtimeManager->tearDown(vmName);
        finishDeploymentAbort(vmName, deleteVm);
        return;
    }

    // Marks the upcoming CrashExit as ours, so onVmExited() does not report it
    // as a QEMU failure.
    m_runtimeManager->runtimeFor(vmName).userInitiatedShutdown = true;

    m_pendingDeploymentAbort.insert(vmName, deleteVm);

    // Deliberately no waitForFinished(): KProcess emits finished() from inside
    // it, so teardown, dialogs and this function would all run nested in this
    // stack frame. Let the signal arrive through the event loop instead;
    // onVmExited() picks the abort up from m_pendingDeploymentAbort.
    process->kill();
}

void MainWindow::finishDeploymentAbort(const QString &vmName, bool deleteVm)
{
    // A failure has been notified already; only a cancellation is news here.
    const bool cancelled = !m_failedDeployments.contains(vmName);
    QString failure = m_failedDeployments.take(vmName);

    // The notification is easily missed, and the VM may be gone with the
    // reason: say it in the window, too. Queued, so that the dialog does not
    // run nested inside the abort.
    const auto reportFailure = [this, &failure, deleteVm]() {
        if (failure.isEmpty())
            return;
        if (deleteVm)
            failure += u"\n\n"_s + i18n("The virtual machine has been deleted.");
        QTimer::singleShot(0, this, [this, failure]() {
            KMessageBox::error(this, failure, i18n("Deployment Failed"));
        });
    };

    // Everything process related is gone by now: VmRuntimeManager::tearDown()
    // has stopped the helpers, removed the sockets, released the network and
    // reset the model's runtime state.
    if (auto *rt = m_runtimeManager->runtime(vmName))
        rt->deployment.reset();

    if (!deleteVm) {
        veModel->clearRuntimeState(vmName);
        updateDetails();
        updateActionStates();
        statusBar()->showMessage(cancelled ? i18n("Deployment of '%1' cancelled.", vmName) : i18n("Deployment of '%1' failed.", vmName));
        if (cancelled)
            notifyEvent(u"deploymentFailed"_s, vmName, i18n("The deployment was cancelled."));
        reportFailure();
        return;
    }

    if (const VmEntry *entry = veModel->entryByName(vmName); entry && entry->config.isEncrypted())
        m_diskKeyStore->removeKey(entry->config.diskKeyId());

    removeVmDir(vmName);

    // Same cleanup deleteVM() does; the old abort path leaked both.
    removeViewerPrefs(vmName);
    m_runtimeManager->dropRuntime(vmName);

    // The log file went with the directory above; close the window before it
    // starts polling a path that no longer exists.
    if (auto logWindow = m_deploymentLogWindows.take(vmName))
        logWindow->close();

    loadVmList();
    onVmSelectionChanged();
    statusBar()->showMessage(cancelled ? i18n("Deployment of '%1' cancelled. VM deleted.", vmName) : i18n("Deployment of '%1' failed. VM deleted.", vmName));
    if (cancelled)
        notifyEvent(u"deploymentFailed"_s, QString(), i18n("The deployment of '%1' was cancelled and the virtual machine deleted.", vmName));
    reportFailure();
}

QString MainWindow::deploymentLogPath(const QString &vmName) const
{
    return getVmDir(vmName).absoluteFilePath(KEMUConst::DeploySerialLogFileName);
}

bool MainWindow::isUnattendedDeployment(const QString &vmName) const
{
    const auto *rt = m_runtimeManager->runtime(vmName);
    return rt && rt->deployment && rt->deployment->type == VmRuntimeInfo::PendingDeployment::Type::CloudImage;
}

void MainWindow::showDeploymentLog(const QString &vmName, bool allowMissing)
{
    if (auto existing = m_deploymentLogWindows.value(vmName)) {
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }

    const QString path = deploymentLogPath(vmName);
    if (!allowMissing && !QFile::exists(path)) {
        KMessageBox::information(this,
                                 i18n("No deployment log is available for '%1'.\n\n"
                                      "Serial output is only recorded for unattended cloud-image deployments.",
                                      vmName),
                                 i18nc("@title:window", "No Deployment Log"));
        return;
    }

    auto *window = new DeploymentLogWindow(vmName, path, this);
    m_deploymentLogWindows.insert(vmName, window);
    window->show();
}

void MainWindow::deployCloudImage(const QString &vmName)
{
    auto *rt = m_runtimeManager->runtime(vmName);
    if (!rt || !rt->deployment)
        return;
    if (m_cloudDeployJobs.contains(vmName))
        return;

    const VmRuntimeInfo::PendingDeployment pd = *rt->deployment;
    const QDir vmDir = getVmDir(vmName);
    const VMConfig config = loadVmConfig(vmDir.absolutePath());

    statusBar()->showMessage(i18n("Deploying '%1'. Preparing cloud image…", vmName));

    auto *job = new CloudDeployJob(vmName, pd.imageLocalPath, vmDir, config.diskSizeGb(), pd.cloudConfig, this);
    job->setDiskKey(pd.diskKey);
    m_cloudDeployJobs.insert(vmName, job);

    if (jobTracker)
        jobTracker->registerJob(job);

    connect(job, &CloudDeployJob::statusMessage, this, [this](const QString &msg) {
        statusBar()->showMessage(msg);
    });

    connect(job, &KJob::finished, this, [this](KJob *kjob) {
        auto *deployJob = qobject_cast<CloudDeployJob *>(kjob);
        if (!deployJob)
            return;

        const QString name = deployJob->vmName();
        const int error = deployJob->error();
        const QString errorText = deployJob->errorText();
        const CloudImageDeployer::Result result = deployJob->result();

        m_cloudDeployJobs.remove(name);
        deployJob->deleteLater();

        // The user can abort while the worker runs; the VM directory may be
        // gone by now. qemu-img keeps writing into an unlinked file until it
        // exits, which costs nothing but temporary space.
        auto *rt = m_runtimeManager->runtime(name);
        if (!rt || !rt->deployment)
            return;

        if (error) {
            statusBar()->showMessage(i18n("Deployment of '%1' failed.", name));
            m_failedDeployments.insert(name, i18n("The deployment of '%1' failed: %2", name, errorText));
            notifyEvent(u"deploymentFailed"_s, name, i18n("The deployment failed: %1", errorText), true);
            abortDeployment(name, /*deleteVm=*/true);
            return;
        }

        const QDir vmDir = getVmDir(name);
        VMConfig config = loadVmConfig(vmDir.absolutePath());
        config.setDiskPath(result.diskPath);
        config.setBootFromIso(false);
        saveVmConfig(vmDir.absolutePath(), config);

        startDeployment(name);
    });

    job->start();
}

void MainWindow::populateUsbMenuFor(const QString &vmName, QMenu *target)
{
    target->clear();

    VmEntry *entry = veModel ? veModel->entryByName(vmName) : nullptr;
    if (!entry || entry->state != VmEntry::State::Running || !entry->qmpClient) {
        auto *a = target->addAction(i18n("VM not running"));
        a->setEnabled(false);
        return;
    }

    const auto &caps = SandboxCapabilities::instance();
    if (!caps.has(SandboxCapabilities::UsbPassthrough)) {
        auto *a = target->addAction(caps.unavailableReason(SandboxCapabilities::UsbPassthrough));
        a->setEnabled(false);
        return;
    }

    const QList<UsbDeviceInfo> devices = UsbEnumerator::enumerate();
    if (devices.isEmpty()) {
        auto *a = target->addAction(i18n("No USB devices found"));
        a->setEnabled(false);
        return;
    }

    target->setToolTipsVisible(true);
    for (const auto &dev : devices) {
        QString label = QStringLiteral("%1  [%2]").arg(dev.displayName(), dev.idString());
        const bool attached = entry->attachedUsb.contains(dev.busKey());
        // Attaching would fail; a click still explains why.
        const bool noAccess = !attached && UsbEnumerator::accessError(dev.busNum, dev.devAddr) != 0;
        if (noAccess)
            label = i18nc("@item:inmenu USB device KEMU may not open", "%1 (no access)", label);
        QAction *action = target->addAction(label);
        action->setCheckable(true);
        action->setChecked(attached);
        if (noAccess)
            action->setToolTip(i18n("No read and write access to %1", UsbEnumerator::devicePath(dev.busNum, dev.devAddr)));
        action->setData(QVariantList{dev.busNum, dev.devAddr, dev.busKey(), dev.qemuId(), vmName}); // carry vmName
        connect(action, &QAction::triggered, this, &MainWindow::onUsbActionTriggered);
    }
}

MainWindow::ExitChoice MainWindow::askExitChoice()
{
    QStringList details;
    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (!e || e->state != VmEntry::State::Running)
            continue;
        details << i18nc("@item VM name and what will happen to it", "%1 - %2", name, VMConfig::toUIString(e->config.exitAction()));
    }

    const auto answer = KMessageBox::warningTwoActionsCancelList(this,
                                                                 i18n("Virtual machines are still running. "
                                                                      "They will be handled as configured:"),
                                                                 details,
                                                                 i18nc("@title:window", "Confirm Exit"),
                                                                 KGuiItem(i18n("Apply and Quit"), u"application-exit"_s),
                                                                 KGuiItem(i18n("Quit Immediately"), u"process-stop"_s),
                                                                 KStandardGuiItem::cancel());

    switch (answer) {
    case KMessageBox::PrimaryAction:
        return ExitChoice::ApplyPolicy;
    case KMessageBox::SecondaryAction:
        return ExitChoice::QuitNow;
    default:
        return ExitChoice::Cancel;
    }
}

void MainWindow::updateSessionInhibitors()
{
    bool anyRunning = false;
    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (e && (e->state == VmEntry::State::Running || e->state == VmEntry::State::Deploying)) {
            anyRunning = true;
            break;
        }
    }
    m_sessionGuard->setShutdownBlocked(anyRunning, i18n("Virtual machines are running"));

    const QList<DbusViewerWindow *> windows = m_runtimeManager->viewerWindows();

    bool inhibitSaver = false;
    if (SettingsDialog::inhibitScreensaverAlways()) {
        inhibitSaver = !windows.isEmpty();
    } else {
        for (DbusViewerWindow *win : windows) {
            if (SettingsDialog::inhibitScreensaverFullscreen() && win->isFullScreen())
                inhibitSaver = true;
            if (SettingsDialog::inhibitScreensaverPointerGrab() && win->displayWidget()->isPointerCaptured())
                inhibitSaver = true;
        }
    }

    m_sessionGuard->setScreensaverInhibited(inhibitSaver, i18n("A virtual machine is in use"));
}

void MainWindow::notifyEvent(const QString &eventId, const QString &vmName, const QString &text, bool urgent)
{
    auto *notification = new KNotification(eventId);
    if (!vmName.isEmpty())
        notification->setTitle(vmName);
    notification->setText(text);
    if (urgent)
        notification->setUrgency(KNotification::HighUrgency);

    KNotificationAction *show = notification->addDefaultAction(i18nc("@action:button", "Show"));
    const QPointer<MainWindow> self(this);
    connect(show, &KNotificationAction::activated, this, [self, notification, vmName]() {
        if (self)
            self->bringUpMainWindow(vmName, notification->xdgActivationToken());
    });

    notification->sendEvent();
}

void MainWindow::bringUpMainWindow(const QString &vmName, const QString &activationToken)
{
    if (!vmName.isEmpty() && veModel->entryByName(vmName))
        selectVmByName(vmName);

    // Wayland only raises a window with the token the notification handed out.
    if (!activationToken.isEmpty())
        KWindowSystem::setCurrentXdgActivationToken(activationToken);
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    KWindowSystem::activateWindow(windowHandle());
}

VmLauncher::Entry MainWindow::launcherEntry(const VMConfig &config) const
{
    VmLauncher::Entry entry;
    entry.vmName = config.name();
    // The UUID survives a rename; a VM without one goes by its name.
    entry.vmRef = config.uuid().isNull() ? config.name() : config.uuid().toString(QUuid::WithoutBraces);
    entry.icon = config.icon(256);

    switch (config.iconSource()) {
    case VMConfig::IconSource::Custom: {
        const QString path = getVmDir(config.name()).absoluteFilePath(VMConfig::customIconFileName());
        if (QFile::exists(path))
            entry.iconPath = path;
        break;
    }
    case VMConfig::IconSource::IconSet:
        entry.iconPath = config.iconSetPath();
        break;
    case VMConfig::IconSource::SystemTheme:
        entry.iconName = config.iconIdentifier();
        break;
    default:
        break;
    }
    if (entry.iconPath.isEmpty() && entry.iconName.isEmpty())
        entry.iconName = KEMUConst::VMDefaultIcon;
    return entry;
}

void MainWindow::toggleLauncher(bool wanted)
{
    const QString vmName = selectedVmName();
    const VmEntry *e = veModel->entryByName(vmName);
    if (!e) {
        updateActionStates();
        return;
    }

    if (!wanted) {
        m_launcher->remove(vmName);
        statusBar()->showMessage(i18n("'%1' was removed from the application menu.", vmName));
        updateActionStates();
        return;
    }

    const QPointer<MainWindow> self(this);
    m_launcher->create(launcherEntry(e->config), [self, vmName](VmLauncher::Result result, const QString &error) {
        if (!self)
            return;
        self->updateActionStates();
        if (result == VmLauncher::Result::Created)
            self->statusBar()->showMessage(i18n("'%1' is in the application menu now.", vmName));
        else if (result == VmLauncher::Result::Failed)
            KMessageBox::error(self, i18n("'%1' could not be added to the application menu:\n%2", vmName, error), i18nc("@title:window", "Application Menu"));
    });
    // Until the portal answers, the box shows what is installed.
    updateActionStates();
}

bool MainWindow::hasTrayIcon() const
{
    return m_trayIcon && TrayIcon::isAvailable();
}

void MainWindow::startFromCommandLine(const QString &vmRef, bool headless, bool discard, bool quitWhenDone)
{
    QString vmName;
    if (veModel->entryByName(vmRef)) {
        vmName = vmRef;
    } else if (const QUuid uuid = QUuid::fromString(vmRef); !uuid.isNull()) {
        const QMap<QString, QUuid> uuids = veModel->vmUuids();
        for (auto it = uuids.cbegin(); it != uuids.cend(); ++it) {
            if (it.value() == uuid) {
                vmName = it.key();
                break;
            }
        }
    }

    if (vmName.isEmpty()) {
        KMessageBox::error(this, i18n("There is no virtual machine '%1'.", vmRef), i18nc("@title:window", "Cannot Start VM"));
        if (quitWhenDone)
            quitApplication();
        return;
    }

    if (quitWhenDone)
        m_quitWhenDoneVm = vmName;

    const VmEntry *entry = veModel->entryByName(vmName);
    if (entry->state == VmEntry::State::Running || entry->state == VmEntry::State::Deploying) {
        if (discard && !entry->discardsChanges)
            KMessageBox::information(this, i18n("'%1' is already running and keeps its changes.", vmName), i18nc("@title:window", "Already Running"));
        if (!headless)
            showVmDisplay(vmName);
        return;
    }

    selectVmByName(vmName);
    if (currentConfig.name() == vmName)
        startVmRun(headless, discard);
    // A start refused right away, after its message, ends a --start process.
    QTimer::singleShot(0, this, &MainWindow::checkQuitWhenDone);
}

void MainWindow::checkQuitWhenDone()
{
    if (m_quitWhenDoneVm.isEmpty() || m_startingVms.contains(m_quitWhenDoneVm))
        return;
    const VmEntry *e = veModel->entryByName(m_quitWhenDoneVm);
    if (e && e->state != VmEntry::State::Stopped && e->state != VmEntry::State::Saved)
        return;

    // Lets the shutdown notification leave before the process does. A host
    // shutdown the VM was armed for needs KEMU for its countdown.
    QTimer::singleShot(500, this, [this, vmName = std::exchange(m_quitWhenDoneVm, {})] {
        if (m_hostShutdownDialog)
            return;
        // Such as the one that tells why QEMU failed. Asks again afterwards,
        // another VM may run by then.
        if (postponedByDialog(this, &MainWindow::checkQuitWhenDone))
            m_quitWhenDoneVm = vmName;
        else
            quitApplication();
    });
}

void MainWindow::showEvent(QShowEvent *event)
{
    KXmlGuiWindow::showEvent(event);
    // Opened by the user: KEMU is more than the one VM's launcher now.
    if (isWindowOpened(this, event))
        m_quitWhenDoneVm.clear();
}

void MainWindow::changeEvent(QEvent *event)
{
    KXmlGuiWindow::changeEvent(event);
    if (isWindowOpened(this, event))
        m_quitWhenDoneVm.clear();
}

bool MainWindow::startsInTray() const
{
    return m_trayIcon && SettingsDialog::startMinimizedToTray() && TrayIcon::isAvailable();
}

void MainWindow::quitApplication()
{
    if (postponedByDialog(this, &MainWindow::quitApplication))
        return;

    m_quitRequested = true;
    // Cancelled, or deferred by the exit policy, whose own close() follows.
    if (!close())
        m_quitRequested = false;
}

void MainWindow::updateTrayIcon()
{
    const bool wanted = SettingsDialog::systemTrayIconEnabled();
    if (wanted == (m_trayIcon != nullptr))
        return;

    if (!wanted) {
        delete m_trayIcon;
        m_trayIcon = nullptr;
        // Nothing else could bring a hidden window back.
        if (isHidden())
            show();
        return;
    }

    m_trayIcon = new TrayIcon(veModel, this, this);
    connect(m_trayIcon, &TrayIcon::startRequested, this, [this](const QString &vmName) {
        selectVmByName(vmName);
        if (currentConfig.name() == vmName)
            startVM();
    });
    connect(m_trayIcon, &TrayIcon::showDisplayRequested, this, &MainWindow::showVmDisplay);
    connect(m_trayIcon, &TrayIcon::shutdownRequested, this, &MainWindow::shutdownVMByName);
    connect(m_trayIcon, &TrayIcon::powerOffRequested, this, &MainWindow::powerOffVMByName);
    connect(m_trayIcon, &TrayIcon::quitRequested, this, &MainWindow::quitApplication);
}

void MainWindow::showVmDisplay(const QString &vmName)
{
    if (DbusViewerWindow *viewer = m_runtimeManager->viewerWindow(vmName)) {
        viewer->setWindowState(viewer->windowState() & ~Qt::WindowMinimized);
        viewer->show();
        viewer->raise();
        viewer->activateWindow();
        return;
    }

    const VmEntry *entry = veModel->entryByName(vmName);
    if (entry && entry->state == VmEntry::State::Deploying && isUnattendedDeployment(vmName)) {
        showDeploymentLog(vmName);
        return;
    }

    // A headless VM: connect a viewer, as a double click in the list does.
    selectVmByName(vmName);
    if (selectedVmName() == vmName)
        reconnectViewer();
}

void MainWindow::applyExitPolicy()
{
    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (!e || e->state != VmEntry::State::Running)
            continue;

        switch (e->config.exitAction()) {
        case VMSpecs::ExitAction::SaveState:
            if (saveStateBlockReason(e).isEmpty()) {
                saveStateVMByName(name, true); // skipConfirm: already confirmed above
            } else {
                // Cannot migrate this VM; fall back to a clean shutdown.
                qCWarning(KEMU) << "Save state not possible for" << name << "- shutting down instead.";
                shutDownConfirmed(name);
            }
            break;
        case VMSpecs::ExitAction::Shutdown:
            shutDownConfirmed(name);
            break;
        case VMSpecs::ExitAction::PowerOff:
            powerOffConfirmed(name);
            break;
        }
    }

    // Poll until nothing is in flight, then close for real. Polling avoids
    // adding completion callbacks to three different teardown paths.
    auto *watch = new QTimer(this);
    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + KEMUConst::kExitPolicyTimeoutMs;
    connect(watch, &QTimer::timeout, this, [this, watch, deadline]() {
        bool busy = false;
        for (const QString &name : veModel->vmNames()) {
            const VmEntry *e = veModel->entryByName(name);
            if (!e)
                continue;
            if (e->state == VmEntry::State::Running || e->state == VmEntry::State::Saving || e->state == VmEntry::State::ShuttingDown)
                busy = true;
        }
        if (busy && QDateTime::currentMSecsSinceEpoch() < deadline)
            return;

        watch->stop();
        watch->deleteLater();
        m_exitPolicyDone = true;
        quitApplication();
    });
    watch->start(500);
}

void MainWindow::setShutdownHostWithGuest(const QString &vmName, bool armed)
{
    const VmEntry *e = veModel->entryByName(vmName);
    if (!e || e->state != VmEntry::State::Running)
        return;

    m_runtimeManager->runtimeFor(vmName).shutdownHostWithGuest = armed;
    pushHostShutdownStateToViewer(vmName);
    if (selectedVmName() == vmName)
        updateActionStates();

    statusBar()->showMessage(armed ? i18n("The host will shut down once '%1' has powered itself off.", vmName)
                                   : i18n("The host will keep running when '%1' shuts down.", vmName));
}

void MainWindow::pushHostShutdownStateToViewer(const QString &vmName)
{
    auto *win = m_runtimeManager->viewerWindow(vmName);
    if (!win)
        return;

    // Same rule as setShutdownHostWithGuest(): deployments end in
    // finalizeDeployment(), and a run that is saving its state is over.
    const VmEntry *e = veModel->entryByName(vmName);
    const bool running = e && e->state == VmEntry::State::Running;

    const auto &caps = SandboxCapabilities::instance();
    const VmRuntimeInfo *rt = m_runtimeManager->runtime(vmName);
    win->setShutdownHostWithGuest(rt && rt->shutdownHostWithGuest,
                                  caps.has(SandboxCapabilities::HostPowerOff) && running,
                                  caps.unavailableReason(SandboxCapabilities::HostPowerOff));
}

QStringList MainWindow::busyVmNames() const
{
    QStringList names;
    for (const QString &name : veModel->vmNames()) {
        const VmEntry *e = veModel->entryByName(name);
        if (e && e->state != VmEntry::State::Stopped && e->state != VmEntry::State::Saved)
            names << name;
    }
    for (auto it = m_cloudDeployJobs.cbegin(); it != m_cloudDeployJobs.cend(); ++it) {
        if (it.value() && !names.contains(it.key()))
            names << it.key();
    }
    return names;
}

void MainWindow::offerHostShutdown(const QString &vmName)
{
    if (m_hostShutdownDialog)
        return;

    const auto &caps = SandboxCapabilities::instance();
    if (!caps.has(SandboxCapabilities::HostPowerOff)) {
        statusBar()->showMessage(caps.unavailableReason(SandboxCapabilities::HostPowerOff));
        return;
    }

    // A power-off would take running guests and pending jobs down hard.
    const auto refuseIfBusy = [this, vmName]() {
        const QStringList busy = busyVmNames();
        if (busy.isEmpty())
            return false;
        KMessageBox::information(this,
                                 i18n("'%1' has shut down, but the host keeps running because these virtual machines "
                                      "are still running or busy:\n\n%2",
                                      vmName,
                                      busy.join(u'\n')),
                                 i18nc("@title:window", "Host Shutdown Skipped"));
        return true;
    };
    if (refuseIfBusy())
        return;

    notifyEvent(u"hostShutdown"_s,
                vmName,
                i18np("The virtual machine has shut down. The host follows in %1 second.",
                      "The virtual machine has shut down. The host follows in %1 seconds.",
                      KEMUConst::kHostShutdownCountdownSec),
                true);

    // No parent: the main window may be minimized or hidden behind other windows.
    m_hostShutdownDialog = new HostShutdownDialog(vmName, KEMUConst::kHostShutdownCountdownSec);
    m_hostShutdownDialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(m_hostShutdownDialog, &QDialog::accepted, this, [this, refuseIfBusy]() {
        if (!refuseIfBusy())
            m_sessionGuard->requestPowerOff();
    });
    m_hostShutdownDialog->show();
    m_hostShutdownDialog->raise();
    m_hostShutdownDialog->activateWindow();
}

QWidget *MainWindow::dialogParentFor(const QString &vmName)
{
    auto *win = m_runtimeManager->viewerWindow(vmName);
    if (win && win->isVisible())
        return win;
    return this;
}

QString MainWindow::openFileFor(const QString &vmName, const QString &caption, const QString &dir, const QString &filter)
{
    const QPointer<QFileDialog> dialog = new QFileDialog(dialogParentFor(vmName), caption, dir, filter);
    dialog->setFileMode(QFileDialog::ExistingFile);
    const bool accepted = dialog->exec() == QDialog::Accepted;
    if (!dialog)
        return {};
    const QString file = accepted ? dialog->selectedFiles().value(0) : QString();
    delete dialog;
    return file;
}

QemuImgProcess::ImageInfo MainWindow::diskInfoFor(const QString &diskPath) const
{
    if (diskPath.isEmpty())
        return {};

    const QFileInfo fi(diskPath);
    if (!fi.exists()) {
        m_diskInfoCache.remove(diskPath);
        return {};
    }

    const auto it = m_diskInfoCache.constFind(diskPath);
    if (it != m_diskInfoCache.cend() && it->lastModified == fi.lastModified() && it->fileSize == fi.size())
        return it->info;

    DiskInfoCacheEntry entry;
    entry.lastModified = fi.lastModified();
    entry.fileSize = fi.size();
    entry.info = QemuImgProcess::inspect(diskPath);
    m_diskInfoCache.insert(diskPath, entry);
    return entry.info;
}
