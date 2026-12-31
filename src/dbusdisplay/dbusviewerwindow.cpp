// SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dbusviewerwindow.h"

#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QIcon>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>

#include <KStandardAction>
#include <KToggleAction>

#include "const.h"
#include "dbusdisplay/displayconsoles.h"
#include "dbusdisplay/screenshot.h"
#include "kemu_dbusdisplay_debug.h"
#include "utils/utils.h"

// =============================================================================
// Constructor
// =============================================================================

DbusViewerWindow::DbusViewerWindow(QemuDisplayListener *listener,
                                   QemuControlConnection *ctrl,
                                   const QString &consolePath,
                                   QemuAudioListener *audioOut,
                                   QemuAudioInListener *audioIn,
                                   bool audioOutConnected,
                                   bool audioInConnected,
                                   bool hasUsbController,
                                   const ViewerDevicePrefs &prefs,
                                   QWidget *parent)
    : QMainWindow(parent)
    , m_ctrl(ctrl)
    , m_consolePath(consolePath)
    , m_listener(listener)
    , m_audioOut(audioOut)
    , m_audioIn(audioIn)
    , m_audioOutConnected(audioOutConnected)
    , m_audioInConnected(audioInConnected)
    , m_hasUsbController(hasUsbController)
    , m_prefs(prefs)
    , m_clipDirection(ClipboardDirection::Off)
{
    // Display widget as the central widget
    m_display = new QemuDisplayWidget(listener, ctrl, consolePath, this);
    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidget(m_display);
    m_scrollArea->setWidgetResizable(false);
    m_scrollArea->setAlignment(Qt::AlignCenter);
    m_scrollArea->setFocusPolicy(Qt::NoFocus);
    // A frame would keep a fullscreen guest a pixel or two short of the screen.
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    setCentralWidget(m_scrollArea);

    // Transient messages belong over the guest image, not in the status bar.
    // The viewport is the right parent: it is always exactly the visible area,
    // while m_display can be much larger than the window.
    m_osd = new OsdOverlay(m_scrollArea->viewport());

    m_sizeMatcher = new SizeMatcher(this);
    connect(m_sizeMatcher, &SizeMatcher::sizeRequested, this, [this](const QSize &size) {
        qCDebug(KEMU_DBUSDISPLAY) << "DbusViewerWindow: asking the guest for" << size;
        QemuDisplayConsoles::setUiInfoAsync(m_ctrl, m_consolePath, QRect(QPoint(0, 0), size));
    });
    connect(m_sizeMatcher, &SizeMatcher::windowShouldFollow, this, &DbusViewerWindow::followGuest);
    connect(m_sizeMatcher, &SizeMatcher::windowSettled, this, &DbusViewerWindow::rememberWindow);
    connect(m_sizeMatcher, &SizeMatcher::notFollowed, this, &DbusViewerWindow::onGuestNotFollowed);
    // Its room also changes without the window: menu and status bar.
    m_scrollArea->installEventFilter(this);

    createActions();
    createMenus();
    createStatusBar();

    // Resolution updates – both paths (Software + DMA-BUF)
    connect(listener, &QemuDisplayListener::scanoutChanged, this, &DbusViewerWindow::onScanoutChanged);
    connect(listener, &QemuDisplayListener::dmaBufScanout, this, &DbusViewerWindow::onScanoutChanged);

    // QEMU termination: Stop notifiers immediately, then close with delay
    connect(listener, &QemuDisplayListener::connectionLost, this, &DbusViewerWindow::onQemuDisconnected);

    connect(m_display, &QemuDisplayWidget::fullscreenToggleRequested, m_actFullscreen, &QAction::trigger);

    connect(m_display, &QemuDisplayWidget::relativeGrabChanged, this, &DbusViewerWindow::onPointerCaptureChanged);
    connect(m_display, &QemuDisplayWidget::pointerModeChanged, this, &DbusViewerWindow::updateMouseStatus);

    m_keyboardShortcutsInhibit = new WaylandKeyboardShortcutsInhibit(this);
    onKeyboardShortcutsInhibitSupportedChanged(m_keyboardShortcutsInhibit->isSupported());
    connect(m_keyboardShortcutsInhibit,
            &WaylandKeyboardShortcutsInhibit::supportedChanged,
            this,
            &DbusViewerWindow::onKeyboardShortcutsInhibitSupportedChanged);
    onKeyboardShortcutsInhibitStateChanged();
    connect(m_keyboardShortcutsInhibit,
            &WaylandKeyboardShortcutsInhibit::inhibitorActiveChanged,
            this,
            &DbusViewerWindow::onKeyboardShortcutsInhibitStateChanged);

    qCDebug(KEMU_DBUSDISPLAY) << "DbusViewerWindow: audioOutConnected=" << m_audioOutConnected << "audioInConnected=" << m_audioInConnected;

    m_actGrabMouse->setEnabled(m_display->isPointerCaptureSupported());

    resize(m_lastWindowSize);
    if (m_prefs.resizeGuest && (!m_prefs.windowSize.isEmpty() || m_prefs.windowMaximized)) {
        m_sizeMatcher->setWindowChosen(true);
        if (!m_prefs.windowSize.isEmpty())
            resize(m_prefs.windowSize.boundedTo(screen()->availableSize()));
        if (m_prefs.windowMaximized)
            setWindowState(windowState() | Qt::WindowMaximized);
    }
    updateViewActions();

    QMetaObject::invokeMethod(
        this,
        [this] {
            setClipboardMode(m_prefs.clipboard);
        },
        Qt::QueuedConnection);
}

DbusViewerWindow::~DbusViewerWindow()
{
    teardownClipboard();
}

void DbusViewerWindow::setAdditionalDisplays(const QList<QPair<uint, uint>> &displays, const QSet<uint> &openDisplays)
{
    setSeveralDisplays(!openDisplays.isEmpty());

    bool rebuild = m_displaysMenu->actions().isEmpty() || displays.size() != m_subDisplayActions.size();
    for (const auto &display : displays) {
        const uint id = display.first;
        if (!m_subDisplayActions.contains(id))
            rebuild = true;
    }

    if (rebuild) {
        m_displaysMenu->clear();
        m_subDisplayActions.clear();
        m_secondaryPlacementActions.clear();
        QAction *primary = m_displaysMenu->addAction(i18n("Display 1 (Primary)"));
        primary->setCheckable(true);
        primary->setChecked(true);
        primary->setEnabled(false);

        for (const auto &[id, head] : displays) {
            QAction *action = m_displaysMenu->addAction(i18n("Display %1", head + 1));
            action->setCheckable(true);
            connect(action, &QAction::triggered, this, [this, id](bool checked) {
                Q_EMIT subDisplayToggled(id, checked);
            });
            m_subDisplayActions.insert(id, action);
        }
        if (!displays.isEmpty()) {
            m_displaysMenu->addSeparator();
            m_secondaryPlacementMenu = m_displaysMenu->addMenu(i18n("Display 2 Position"));
            const auto addPlacement = [this](const QString &label, MultiheadMouseMapping::SecondaryPlacement placement) {
                QAction *action = m_secondaryPlacementMenu->addAction(label);
                action->setCheckable(true);
                connect(action, &QAction::triggered, this, [this, placement] {
                    Q_EMIT secondaryPlacementChanged(placement);
                });
                m_secondaryPlacementActions.insert(int(placement), action);
            };
            addPlacement(i18n("Detect Automatically"), MultiheadMouseMapping::SecondaryPlacement::Automatic);
            m_secondaryPlacementMenu->addSeparator();
            addPlacement(i18n("Right of Display 1"), MultiheadMouseMapping::SecondaryPlacement::Right);
            addPlacement(i18n("Left of Display 1"), MultiheadMouseMapping::SecondaryPlacement::Left);
            addPlacement(i18n("Above Display 1"), MultiheadMouseMapping::SecondaryPlacement::Above);
            addPlacement(i18n("Below Display 1"), MultiheadMouseMapping::SecondaryPlacement::Below);
            QAction *custom = m_secondaryPlacementMenu->addAction(i18n("Custom Position…"));
            custom->setCheckable(true);
            m_secondaryPlacementActions.insert(int(MultiheadMouseMapping::SecondaryPlacement::Custom), custom);
            connect(custom, &QAction::triggered, this, [this] {
                // Not exec(): the window goes away when the VM exits, and with
                // it any dialog of its own, so no event loop may run in here.
                auto *dialog = new QDialog(this);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->setWindowTitle(i18n("Display 2 Position"));
                auto *layout = new QVBoxLayout(dialog);
                auto *description = new QLabel(i18n("Enter the top-left position of Display 2 relative to Display 1 (0, 0)."), dialog);
                description->setWordWrap(true);
                layout->addWidget(description);
                auto *form = new QFormLayout;
                auto *x = new QSpinBox(dialog);
                auto *y = new QSpinBox(dialog);
                x->setRange(-32768, 32768);
                y->setRange(-32768, 32768);
                x->setValue(m_secondaryPosition.x());
                y->setValue(m_secondaryPosition.y());
                form->addRow(i18n("X position (px):"), x);
                form->addRow(i18n("Y position (px):"), y);
                layout->addLayout(form);
                auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
                connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
                connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
                layout->addWidget(buttons);
                connect(dialog, &QDialog::accepted, this, [this, x, y] {
                    Q_EMIT secondaryPositionChanged(QPoint(x->value(), y->value()));
                });
                connect(dialog, &QDialog::rejected, this, [this] {
                    setSecondaryDisplayPlacement(m_secondaryPlacement);
                });
                dialog->open();
            });
            setSecondaryDisplayPlacement(m_secondaryPlacement);
            updateSecondaryPlacementMenu();
        } else {
            m_secondaryPlacementMenu = nullptr;
        }
    }

    for (const auto &[id, head] : displays) {
        QAction *action = m_subDisplayActions.value(id);
        action->setText(i18n("Display %1", head + 1));
        QSignalBlocker blocker(action);
        action->setChecked(openDisplays.contains(id));
    }
    if (rebuild)
        updateMouseStatus();
}

void DbusViewerWindow::setSecondaryDisplayPlacement(MultiheadMouseMapping::SecondaryPlacement placement)
{
    m_secondaryPlacement = placement;
    for (auto it = m_secondaryPlacementActions.cbegin(); it != m_secondaryPlacementActions.cend(); ++it) {
        QSignalBlocker blocker(it.value());
        it.value()->setChecked(it.key() == int(placement));
    }
}

void DbusViewerWindow::setDisplayLayoutFromAgent(bool fromAgent)
{
    m_layoutFromAgent = fromAgent;
    updateSecondaryPlacementMenu();
    updateMouseStatus();
}

void DbusViewerWindow::updateSecondaryPlacementMenu()
{
    if (!m_secondaryPlacementMenu)
        return;
    // The agent reports the guest's own arrangement, there is nothing to choose.
    m_secondaryPlacementMenu->setTitle(m_layoutFromAgent ? i18n("Display 2 Position: Reported by kemu-agent") : i18n("Display 2 Position"));
    m_secondaryPlacementMenu->menuAction()->setEnabled(!m_layoutFromAgent);
}

void DbusViewerWindow::setSecondaryDisplayPosition(const QPoint &position)
{
    m_secondaryPosition = position;
}

void DbusViewerWindow::showLayoutDetectionFailed()
{
    // The status bar is hidden in fullscreen, the OSD only fits a short line.
    showOsd(i18nc("@info:status", "Monitor arrangement not detected"), 5000);
    statusBar()->showMessage(i18nc("@info:status",
                                   "The monitor arrangement of the guest could not be detected. Install kemu-agent in the guest "
                                   "(Devices → Insert kemu-agent CD Image) or choose View → Displays → Display 2 Position."),
                             30000);
}

// =============================================================================
// Screenshot
// =============================================================================

void DbusViewerWindow::saveScreenshot()
{
    saveScreenshotInteractively(this, m_display->captureGuestFrame(), windowTitle(), [this](const QString &filePath) {
        const QString message = i18n("Screenshot saved to %1", filePath);
        if (statusBar()->isVisible())
            statusBar()->showMessage(message);
        else
            showOsd(message, 3000);
    });
}

// =============================================================================
// Create Actions
// =============================================================================

void DbusViewerWindow::createActions()
{
    // --- Machine ---
    m_actShutdown = new QAction(QIcon::fromTheme(u"system-shutdown"_s), i18n("Shut &Down"), this);
    m_actShutdown->setStatusTip(i18n("Send ACPI power-down signal to the guest"));
    connect(m_actShutdown, &QAction::triggered, this, &DbusViewerWindow::shutdownRequested);

    m_actReset = new QAction(QIcon::fromTheme(u"system-reboot"_s), i18n("&Reset"), this);
    m_actReset->setStatusTip(i18n("Reset the virtual machine (hard reset)"));
    connect(m_actReset, &QAction::triggered, this, &DbusViewerWindow::resetRequested);

    m_actPowerOff = new QAction(QIcon::fromTheme(u"process-stop"_s), i18n("Power &Off"), this);
    m_actPowerOff->setStatusTip(i18n("Force power-off the virtual machine (may cause data loss)"));
    connect(m_actPowerOff, &QAction::triggered, this, &DbusViewerWindow::powerOffRequested);

    m_actShutdownHost = new QAction(QIcon::fromTheme(u"system-shutdown"_s), i18n("Shut Down &Host with Guest"), this);
    m_actShutdownHost->setCheckable(true);
    m_actShutdownHost->setStatusTip(i18n("Shut down the host once the guest has powered itself off"));
    connect(m_actShutdownHost, &QAction::triggered, this, [this](bool armed) {
        showOsd(armed ? i18n("The host will shut down with the guest") : i18n("The host will keep running"));
        Q_EMIT shutdownHostWithGuestToggled(armed);
    });

    m_actSendCAD = new QAction(i18n("Send Ctrl+Alt+&Del"), this);
    m_actSendCAD->setStatusTip(i18n("Send the Ctrl+Alt+Del key sequence to the guest"));
    connect(m_actSendCAD, &QAction::triggered, m_display, &QemuDisplayWidget::sendCtrlAltDel);

    m_actSendSysRq = new QAction(i18n("Send SysRq"), this);
    m_actSendSysRq->setStatusTip(i18n("Send the SysRq key to the guest"));
    connect(m_actSendSysRq, &QAction::triggered, m_display, &QemuDisplayWidget::sendSysRq);

    m_actSendAltSysRq = new QAction(i18n("Send Alt+SysRq"), this);
    m_actSendAltSysRq->setStatusTip(i18n("Send the Alt+SysRq key sequence to the guest"));
    connect(m_actSendAltSysRq, &QAction::triggered, m_display, &QemuDisplayWidget::sendAltSysRq);

    m_actSendCtrlAltShiftEsc = new QAction(i18n("Send Ctrl+Alt+Shift+Esc"), this);
    m_actSendCtrlAltShiftEsc->setStatusTip(i18n("Send the Ctrl+Alt+Shift+Esc key sequence to the guest"));
    connect(m_actSendCtrlAltShiftEsc, &QAction::triggered, m_display, &QemuDisplayWidget::sendCtrlAltShiftEsc);

    m_actSnapshots = new QAction(QIcon::fromTheme(u"camera-photo"_s), i18n("Manage &Snapshots…"), this);
    m_actSnapshots->setStatusTip(i18n("Open the snapshot manager for this VM"));
    connect(m_actSnapshots, &QAction::triggered, this, &DbusViewerWindow::snapshotManagerRequested);

    m_actScreenshot = new QAction(QIcon::fromTheme(u"spectacle"_s), i18n("Save &Screenshot…"), this);
    m_actScreenshot->setStatusTip(i18n("Capture the guest display at its native resolution"));
    connect(m_actScreenshot, &QAction::triggered, this, &DbusViewerWindow::saveScreenshot);

    m_actQuit = new QAction(QIcon::fromTheme(u"window-close"_s), i18n("&Quit Viewer"), this);
    m_actQuit->setShortcut(QKeySequence(u"Ctrl+W"_s));
    m_actQuit->setStatusTip(i18n("Close the viewer window (the VM keeps running)"));
    connect(m_actQuit, &QAction::triggered, this, &QWidget::close);

    // --- View ---
    m_actFullscreen = new QAction(i18n("&Fullscreen"), this);
    m_actFullscreen->setShortcut(QKeySequence(Qt::Key_F11));
    m_actFullscreen->setCheckable(true);
    m_actFullscreen->setStatusTip(i18n("Toggle fullscreen mode"));
    connect(m_actFullscreen, &QAction::toggled, this, &DbusViewerWindow::onToggleFullscreen);

    m_actShowStatusBar = KStandardAction::showStatusbar(this, &DbusViewerWindow::onToggleStatusBar, this);
    m_actShowStatusBar->setChecked(m_statusBarShown);

    m_actResizeGuest = new QAction(i18n("&Resize Guest with Window"), this);
    m_actResizeGuest->setCheckable(true);
    m_actResizeGuest->setChecked(m_prefs.resizeGuest);
    m_actResizeGuest->setStatusTip(i18n("Keep the guest display as large as the window; it is scaled if the guest cannot change its resolution"));
    connect(m_actResizeGuest, &QAction::toggled, this, &DbusViewerWindow::onToggleResizeGuest);

    m_actZoomIn = new QAction(i18n("Zoom &In"), this);
    m_actZoomIn->setShortcut(QKeySequence::ZoomIn);
    m_actZoomIn->setStatusTip(i18n("Increase zoom level"));
    connect(m_actZoomIn, &QAction::triggered, this, &DbusViewerWindow::onZoomIn);

    m_actZoomOut = new QAction(i18n("Zoom &Out"), this);
    m_actZoomOut->setShortcut(QKeySequence::ZoomOut);
    m_actZoomOut->setStatusTip(i18n("Decrease zoom level"));
    connect(m_actZoomOut, &QAction::triggered, this, &DbusViewerWindow::onZoomOut);

    m_actZoomReset = new QAction(QIcon::fromTheme(u"zoom-original"_s), i18n("&Zoom to 100%"), this);
    m_actZoomReset->setShortcut(QKeySequence(u"Ctrl+Shift+R"_s));
    m_actZoomReset->setStatusTip(i18n("Show the guest display at its native pixel size, and fit the window to it"));
    connect(m_actZoomReset, &QAction::triggered, this, &DbusViewerWindow::onZoomReset);

    m_actGrabMouse = new QAction(QIcon::fromTheme(u"input-mouse"_s), i18n("&Capture Mouse"), this);
    m_actGrabMouse->setCheckable(true);
    m_actGrabMouse->setStatusTip(i18n("Confine the mouse pointer to the VM (release with Ctrl+Alt+G)"));
    if (!m_display->isPointerCaptureSupported()) {
        m_actGrabMouse->setEnabled(false);
        m_actGrabMouse->setToolTip(i18nc("@info:tooltip", "Pointer capture requires a Wayland session"));
    }
    connect(m_actGrabMouse, &QAction::toggled, m_display, &QemuDisplayWidget::setPointerCaptured);

    m_actKeyboardShortcutsInhibit = new QAction(QIcon::fromTheme(u"input-keyboard"_s), i18n("&Inhibit keyboard shortcuts"), this);
    m_actKeyboardShortcutsInhibit->setCheckable(true);
    m_actKeyboardShortcutsInhibit->setStatusTip(i18n("Disable global keyboard shortcuts when this window is focused"));
    connect(m_actKeyboardShortcutsInhibit, &QAction::toggled, m_display, [this](bool checked) {
        if (!setKeyboardShortcutsInhibited(checked)) {
            m_actKeyboardShortcutsInhibit->setChecked(!checked);
        }
    });

    // --- Devices: Audio ---
    m_actAudioOut = new QAction(i18n("Audio &Output"), this);
    m_actAudioOut->setCheckable(true);
    m_actAudioOut->setChecked(m_audioOutConnected);
    m_actAudioOut->setEnabled(m_audioOutConnected);
    if (m_audioOutConnected) {
        m_actAudioOut->setStatusTip(i18n("Toggle audio output (playback)"));
    } else {
        m_actAudioOut->setStatusTip(
            i18n("Audio runs via system audio – start QEMU "
                 "with -audiodev dbus for D-Bus control"));
    }
    connect(m_actAudioOut, &QAction::toggled, this, &DbusViewerWindow::onToggleAudioOut);

    m_actAudioIn = new QAction(i18n("Audio &Input (Microphone)"), this);
    m_actAudioIn->setCheckable(true);
    m_actAudioIn->setChecked(m_audioInConnected);
    m_actAudioIn->setEnabled(m_audioInConnected);
    if (m_audioInConnected) {
        m_actAudioIn->setStatusTip(i18n("Toggle audio input (microphone)"));
    } else {
        m_actAudioIn->setStatusTip(
            i18n("Microphone runs via system audio – start QEMU with -audiodev "
                 "dbus for D-Bus control"));
    }
    connect(m_actAudioIn, &QAction::toggled, this, &DbusViewerWindow::onToggleAudioIn);

    // --- Devices: Removable media ---
    m_actChangeIso = new QAction(QIcon::fromTheme(u"media-optical"_s), i18n("&Change Image…"), this);
    m_actChangeIso->setStatusTip(i18n("Insert or replace the CD/DVD image"));
    connect(m_actChangeIso, &QAction::triggered, this, &DbusViewerWindow::changeIsoRequested);

    m_actEjectIso = new QAction(QIcon::fromTheme(u"media-eject"_s), i18n("&Eject"), this);
    m_actEjectIso->setStatusTip(i18n("Eject the current CD/DVD image"));
    m_actEjectIso->setEnabled(false);
    connect(m_actEjectIso, &QAction::triggered, this, &DbusViewerWindow::ejectIsoRequested);

    m_actInsertAgentMedium = new QAction(QIcon::fromTheme(u"media-optical"_s), i18n("&Insert kemu-agent CD Image…"), this);
    m_actInsertAgentMedium->setStatusTip(i18n("Insert a CD image with kemu-agent, which shares the clipboard and reports the monitor layout of Linux guests"));
    m_actInsertAgentMedium->setToolTip(m_actInsertAgentMedium->statusTip());
    connect(m_actInsertAgentMedium, &QAction::triggered, this, &DbusViewerWindow::insertAgentMediumRequested);

    m_actChangeFloppy = new QAction(QIcon::fromTheme(u"media-floppy"_s), i18n("&Change Image…"), this);
    m_actChangeFloppy->setStatusTip(i18n("Insert or replace the floppy image"));
    connect(m_actChangeFloppy, &QAction::triggered, this, &DbusViewerWindow::changeFloppyRequested);

    m_actEjectFloppy = new QAction(QIcon::fromTheme(u"media-eject"_s), i18n("&Eject"), this);
    m_actEjectFloppy->setStatusTip(i18n("Eject the current floppy image"));
    m_actEjectFloppy->setEnabled(false);
    connect(m_actEjectFloppy, &QAction::triggered, this, &DbusViewerWindow::ejectFloppyRequested);

    // --- Devices: Clipboard ---
    // First line of the menu while a running agent cannot carry the
    // clipboard: why (updateClipboardMenu()).
    m_actClipHint = new QAction(QIcon::fromTheme(u"dialog-information"_s), QString(), this);
    m_actClipHint->setEnabled(false);
    m_actClipHint->setVisible(false);

    auto *clipGroup = new QActionGroup(this);
    clipGroup->setExclusive(true);

    m_actClipOff = new QAction(i18n("Off"), this);
    m_actClipOff->setCheckable(true);
    m_actClipOff->setChecked(true);
    clipGroup->addAction(m_actClipOff);
    connect(m_actClipOff, &QAction::triggered, this, &DbusViewerWindow::onClipboardOff);

    m_actClipToHost = new QAction(i18n("Guest -> Host"), this);
    m_actClipToHost->setCheckable(true);
    clipGroup->addAction(m_actClipToHost);
    connect(m_actClipToHost, &QAction::triggered, this, &DbusViewerWindow::onClipboardToHost);

    m_actClipToGuest = new QAction(i18n("Host -> Guest"), this);
    m_actClipToGuest->setCheckable(true);
    clipGroup->addAction(m_actClipToGuest);
    connect(m_actClipToGuest, &QAction::triggered, this, &DbusViewerWindow::onClipboardToGuest);

    m_actClipBoth = new QAction(i18n("<-> Bidirectional"), this);
    m_actClipBoth->setCheckable(true);
    clipGroup->addAction(m_actClipBoth);
    connect(m_actClipBoth, &QAction::triggered, this, &DbusViewerWindow::onClipboardBoth);

    m_actClipFilterPasswords = new QAction(i18nc("@action:inmenu", "Filter Passwords"), this);
    m_actClipFilterPasswords->setCheckable(true);
    m_actClipFilterPasswords->setStatusTip(i18nc("@info:status", "Keep entries that password managers mark as secret on the host"));
    m_actClipFilterPasswords->setChecked(m_prefs.clipboardFilterPasswords); // before connect(): no spurious toggle
    connect(m_actClipFilterPasswords, &QAction::toggled, this, &DbusViewerWindow::onToggleClipboardFilterPasswords);

    m_actClipPrimary = new QAction(i18nc("@action:inmenu", "Share Selection (Middle Click)"), this);
    m_actClipPrimary->setCheckable(true);
    m_actClipPrimary->setStatusTip(i18nc("@info:status", "Share selected text as well, for pasting with the middle mouse button"));
    m_actClipPrimary->setChecked(m_prefs.clipboardPrimary);
    connect(m_actClipPrimary, &QAction::toggled, this, &DbusViewerWindow::onToggleClipboardPrimary);

    // Off by default: with it, the guest writes files on the host.
    m_actClipFiles = new QAction(i18nc("@action:inmenu", "Share Files"), this);
    m_actClipFiles->setCheckable(true);
    m_actClipFiles->setStatusTip(i18nc("@info:status", "Copy files and folders in the guest and paste them on the host, and the other way round"));
    m_actClipFiles->setChecked(m_prefs.clipboardFiles);
    connect(m_actClipFiles, &QAction::toggled, this, &DbusViewerWindow::onToggleClipboardFiles);

    m_clipFilesLimitMenu = new QMenu(i18nc("@title:menu", "File Size Limit"), this);
    auto *limitGroup = new QActionGroup(this);
    QList<int> limits{64, 256, 1024, 4096};
    if (!limits.contains(m_prefs.clipboardFilesLimitMiB)) {
        limits.append(m_prefs.clipboardFilesLimitMiB); // set by hand in the configuration
        std::sort(limits.begin(), limits.end());
    }
    for (const int limit : std::as_const(limits)) {
        QAction *action = m_clipFilesLimitMenu->addAction(limit >= 1024 && limit % 1024 == 0 ? i18nc("@action:inmenu", "%1 GiB per Copy", limit / 1024)
                                                                                             : i18nc("@action:inmenu", "%1 MiB per Copy", limit));
        action->setCheckable(true);
        action->setChecked(limit == m_prefs.clipboardFilesLimitMiB);
        limitGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, limit] {
            onClipboardFilesLimit(limit);
        });
    }
    m_clipFilesLimitMenu->setEnabled(m_prefs.clipboardFiles);

    // -- Devices: Network ---
    m_actNetworkLink = new QAction(i18nc("@action:inmenu", "&Network Connected"), this);
    m_actNetworkLink->setCheckable(true);
    m_actNetworkLink->setIcon(QIcon::fromTheme(u"network-wired"_s));
    m_actNetworkLink->setToolTip(i18nc("@info:tooltip", "Plug or unplug the virtual network cable"));
    m_actNetworkLink->setChecked(m_prefs.networkLinkUp); // before connect(): no spurious toggle
    connect(m_actNetworkLink, &QAction::toggled, this, &DbusViewerWindow::onToggleNetworkLink);

    // --- Help ---
    m_actAbout = new QAction(i18n("&About…"), this);
    connect(m_actAbout, &QAction::triggered, this, &DbusViewerWindow::onAbout);
}

// =============================================================================
// Create Menus
// =============================================================================

void DbusViewerWindow::createMenus()
{
    // Machine
    QMenu *machineMenu = menuBar()->addMenu(i18n("&Machine"));
    machineMenu->addAction(m_actShutdown);
    machineMenu->addAction(m_actReset);
    machineMenu->addAction(m_actPowerOff);
    machineMenu->addSeparator();
    machineMenu->addAction(m_actShutdownHost);
    machineMenu->addSeparator();
    machineMenu->addAction(m_actSnapshots);
    machineMenu->addSeparator();
    machineMenu->addAction(m_actQuit);

    // View
    QMenu *viewMenu = menuBar()->addMenu(i18n("&View"));
    viewMenu->addAction(m_actFullscreen);
    viewMenu->addAction(m_actShowStatusBar);
    viewMenu->addSeparator();
    viewMenu->addAction(m_actResizeGuest);
    viewMenu->addAction(m_actZoomIn);
    viewMenu->addAction(m_actZoomOut);
    viewMenu->addAction(m_actZoomReset);
    viewMenu->addSeparator();
    viewMenu->addAction(m_actScreenshot);
    viewMenu->addSeparator();
    m_displaysMenu = viewMenu->addMenu(i18n("&Displays"));
    setAdditionalDisplays({}, {});

    // Devices
    QMenu *devicesMenu = menuBar()->addMenu(i18n("&Devices"));

    devicesMenu->addAction(m_actAudioOut);
    devicesMenu->addAction(m_actAudioIn);
    devicesMenu->addSeparator();

    QMenu *mouseMenu = devicesMenu->addMenu(i18n("&Mouse"));
    mouseMenu->setToolTipsVisible(true);
    mouseMenu->addAction(m_actGrabMouse);

    QMenu *keyboardMenu = devicesMenu->addMenu(i18n("&Keyboard"));
    keyboardMenu->setToolTipsVisible(true);
    keyboardMenu->addAction(m_actKeyboardShortcutsInhibit);
    keyboardMenu->addSeparator();
    keyboardMenu->addAction(m_actSendCAD);
    keyboardMenu->addAction(m_actSendCtrlAltShiftEsc);
    keyboardMenu->addSeparator();
    keyboardMenu->addAction(m_actSendAltSysRq);
    keyboardMenu->addAction(m_actSendSysRq);
    keyboardMenu->addSeparator();
    QMenu *numberMenu = keyboardMenu->addMenu(i18n("Send Ctrl+Alt+&Number"));
    for (int number = 1; number <= 10; ++number) {
        const int digit = number % 10;
        QAction *action = numberMenu->addAction(i18n("Ctrl+Alt+%1", digit));
        action->setStatusTip(i18n("Send Ctrl+Alt+%1 to the guest", digit));
        connect(action, &QAction::triggered, m_display, [this, digit] {
            m_display->sendCtrlAltNumber(digit);
        });
    }

    devicesMenu->addSeparator();

    m_cdMenu = devicesMenu->addMenu(QIcon::fromTheme(u"media-optical"_s), i18n("&CD/DVD"));
    m_cdMenu->addAction(m_actChangeIso);
    m_cdMenu->addAction(m_actEjectIso);

    m_floppyMenu = devicesMenu->addMenu(QIcon::fromTheme(u"media-floppy"_s), i18n("&Floppy"));
    m_floppyMenu->addAction(m_actChangeFloppy);
    m_floppyMenu->addAction(m_actEjectFloppy);

    devicesMenu->addSeparator();

    // USB submenu (populated by MainWindow on aboutToShow)
    m_usbMenu = devicesMenu->addMenu(QIcon::fromTheme(u"drive-removable-media-usb"_s), i18n("&USB Devices"));
    m_usbMenu->setEnabled(m_hasUsbController);
    if (!m_hasUsbController) {
        auto *a = m_usbMenu->addAction(i18n("No USB controller configured"));
        a->setEnabled(false);
    }
    devicesMenu->addSeparator();

    m_clipMenu = devicesMenu->addMenu(i18n("&Clipboard"));
    // Disabled entries say why.
    devicesMenu->setToolTipsVisible(true);
    m_clipMenu->setToolTipsVisible(true);
    m_clipMenu->addAction(m_actClipHint);
    m_clipHintSeparator = m_clipMenu->addSeparator();
    m_clipHintSeparator->setVisible(false);
    m_clipMenu->addAction(m_actClipOff);
    m_clipMenu->addAction(m_actClipToHost);
    m_clipMenu->addAction(m_actClipToGuest);
    m_clipMenu->addAction(m_actClipBoth);
    m_clipMenu->addSeparator();
    m_clipMenu->addAction(m_actClipFilterPasswords);
    m_clipMenu->addAction(m_actClipPrimary);
    m_clipMenu->addSeparator();
    m_clipMenu->addAction(m_actClipFiles);
    m_clipMenu->addMenu(m_clipFilesLimitMenu);

    devicesMenu->addSeparator();
    devicesMenu->addAction(m_actNetworkLink);

    devicesMenu->addSeparator();
    devicesMenu->addAction(m_actInsertAgentMedium);

    // Help
    QMenu *helpMenu = menuBar()->addMenu(i18n("&Help"));
    helpMenu->addAction(m_actAbout);
}

// =============================================================================
// Status Bar
// =============================================================================

void DbusViewerWindow::createStatusBar()
{
    m_lblResolution = new QLabel(u"–"_s, this);
    m_lblResolution->setAlignment(Qt::AlignCenter);
    m_lblResolution->setAccessibleName(i18nc("@info:whatsthis", "Guest resolution"));
    m_lblResolution->setToolTip(i18nc("@info:tooltip", "Resolution reported by the guest"));

    // Secondary information, and setForegroundRole() follows colour scheme
    // changes where a hand-patched palette would go stale.
    m_lblResolution->setForegroundRole(QPalette::PlaceholderText);

    // Fixed width from the widest plausible value: a mode switch must not
    // reflow the whole bar.
    m_lblResolution->setFixedWidth(m_lblResolution->fontMetrics().horizontalAdvance(u"8888 × 8888"_s) + 8);

    m_indGraphics = new StatusIndicator(this);
    // Not every icon theme has a GPU; a display stands in.
    QString graphicsIcon = u"video-display"_s;
    for (const QString &name : {u"gpu"_s, u"video-card"_s}) {
        if (QIcon::hasThemeIcon(name)) {
            graphicsIcon = name;
            break;
        }
    }
    m_indGraphics->setIconNames(graphicsIcon, graphicsIcon);
    m_indGraphics->setAccessibleName(i18nc("@info:whatsthis", "3D acceleration"));
    m_indGraphics->setVisible(false); // until setGraphicsRequest() asks for 3D

    m_indCdrom = new StatusIndicator(this);
    m_indCdrom->setIconNames(u"media-optical"_s, u"media-optical"_s);
    m_indCdrom->setAccessibleName(i18nc("@info:whatsthis", "CD/DVD drive"));
    m_indCdrom->setPopupMenu(m_cdMenu);

    m_indFloppy = new StatusIndicator(this);
    m_indFloppy->setIconNames(u"media-floppy"_s, u"media-floppy"_s);
    m_indFloppy->setAccessibleName(i18nc("@info:whatsthis", "Floppy drive"));
    m_indFloppy->setPopupMenu(m_floppyMenu);

    m_indUsb = new StatusIndicator(this);
    m_indUsb->setIconNames(u"drive-removable-media-usb"_s, u"drive-removable-media-usb"_s);
    m_indUsb->setAccessibleName(i18nc("@info:whatsthis", "USB devices"));
    m_indUsb->setPopupMenu(m_usbMenu);

    m_indNetwork = new StatusIndicator(this);
    m_indNetwork->setIconNames(u"network-wired-activated"_s, u"network-disconnect"_s);
    m_indNetwork->setAccessibleName(i18nc("@info:whatsthis", "Network"));
    m_indNetwork->setVisible(false); // until setNetworkState() says otherwise
    // trigger() is a no-op while the action is disabled, which is exactly the
    // guard we want during a pending QMP link change.
    connect(m_indNetwork, &StatusIndicator::activated, m_actNetworkLink, &QAction::trigger);

    m_indGuestAgent = new StatusIndicator(this);
    // The QEMU logo, dimmed while the agent is not connected. Presence icons
    // stand in when the logo is not installed.
    const QString qemuLogo = QStandardPaths::locate(QStandardPaths::GenericDataLocation, KEMUConst::QemuLogoPath);
    if (qemuLogo.isEmpty())
        m_indGuestAgent->setIconNames(u"user-online"_s, u"user-offline"_s);
    else
        m_indGuestAgent->setIconNames(qemuLogo, qemuLogo);
    m_indGuestAgent->setAccessibleName(i18nc("@info:whatsthis", "QEMU guest agent"));
    m_indGuestAgent->setVisible(false); // until setGuestAgentState() says otherwise
    connect(m_indGuestAgent, &StatusIndicator::activated, this, [this] {
        // The address is what one usually needs from here, e.g. for ssh.
        if (m_guestAgent.addresses.isEmpty())
            return;
        QGuiApplication::clipboard()->setText(m_guestAgent.addresses.first());
        statusBar()->showMessage(i18n("%1 copied to clipboard", m_guestAgent.addresses.first()), 3000);
    });

    m_indKemuAgent = new StatusIndicator(this);
    // KEMU's own icon for its own agent, beside the QEMU logo of qemu-ga.
    const QString kemuIcon = QIcon::hasThemeIcon(u"org.kde.kemu"_s) ? u"org.kde.kemu"_s : u"preferences-desktop-display"_s;
    m_indKemuAgent->setIconNames(kemuIcon, kemuIcon);
    m_indKemuAgent->setAccessibleName(i18nc("@info:whatsthis", "KEMU agent"));
    m_indKemuAgent->setVisible(false); // until setKemuAgent() brings a channel
    m_kemuAgentMenu = new QMenu(this);
    m_kemuAgentMenu->setToolTipsVisible(true);
    m_kemuAgentMenu->addAction(m_actInsertAgentMedium);
    m_indKemuAgent->setPopupMenu(m_kemuAgentMenu);

    m_indClipboard = new StatusIndicator(this);
    m_indClipboard->setIconNames(u"edit-paste"_s, u"edit-paste"_s);
    m_indClipboard->setAccessibleName(i18nc("@info:whatsthis", "Clipboard sharing"));
    m_indClipboard->setPopupMenu(m_clipMenu);

    m_indAudioIn = new StatusIndicator(this);
    m_indAudioIn->setIconNames(u"audio-input-microphone"_s, u"audio-input-microphone-muted"_s);
    m_indAudioIn->setAccessibleName(i18nc("@info:whatsthis", "Microphone"));
    connect(m_indAudioIn, &StatusIndicator::activated, m_actAudioIn, &QAction::trigger);

    m_indAudioOut = new StatusIndicator(this);
    m_indAudioOut->setIconNames(u"audio-volume-high"_s, u"audio-volume-muted"_s);
    m_indAudioOut->setAccessibleName(i18nc("@info:whatsthis", "Audio output"));
    connect(m_indAudioOut, &StatusIndicator::activated, m_actAudioOut, &QAction::trigger);

    m_indMouse = new StatusIndicator(this);
    m_indMouse->setIconNames(u"input-mouse"_s, u"input-mouse"_s);
    m_indMouse->setAccessibleName(i18nc("@info:whatsthis", "Pointer"));
    connect(m_indMouse, &StatusIndicator::activated, m_actGrabMouse, &QAction::trigger);

    m_indKeyboardShortcutsInhibit = new StatusIndicator(this);
    m_indKeyboardShortcutsInhibit->setAccessibleName(i18nc("@info:whatsthis", "Keyboard Shortcuts Inhibit"));
    connect(m_indKeyboardShortcutsInhibit, &StatusIndicator::activated, m_actKeyboardShortcutsInhibit, &QAction::toggle);

    statusBar()->addPermanentWidget(m_lblResolution);
    statusBar()->addPermanentWidget(m_indGraphics);
    statusBar()->addPermanentWidget(m_indCdrom);
    statusBar()->addPermanentWidget(m_indFloppy);
    statusBar()->addPermanentWidget(m_indUsb);
    statusBar()->addPermanentWidget(m_indNetwork);
    statusBar()->addPermanentWidget(m_indClipboard);
    statusBar()->addPermanentWidget(m_indAudioIn);
    statusBar()->addPermanentWidget(m_indAudioOut);
    statusBar()->addPermanentWidget(m_indMouse);
    statusBar()->addPermanentWidget(m_indKeyboardShortcutsInhibit);
    statusBar()->addPermanentWidget(m_indKemuAgent);
    statusBar()->addPermanentWidget(m_indGuestAgent);

    updateStatusBar();
    updateMouseStatus();
    statusBar()->showMessage(i18n("Ready - connected to %1", m_consolePath), 5000);
}

void DbusViewerWindow::updateStatusBar()
{
    // Audio output
    if (!m_audioOutConnected) {
        m_indAudioOut->setStatus(StatusIndicator::Unavailable,
                                 i18nc("@info:tooltip",
                                       "Audio output: system audio.\n"
                                       "D-Bus audio not available - start QEMU with "
                                       "-audiodev dbus,id=snd0 -machine audiodev=snd0"));
    } else if (m_actAudioOut->isChecked()) {
        m_indAudioOut->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "Audio output active - click to mute"));
    } else {
        m_indAudioOut->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Audio output muted - click to unmute"));
    }

    // Audio input
    if (!m_audioInConnected) {
        m_indAudioIn->setStatus(StatusIndicator::Unavailable,
                                i18nc("@info:tooltip",
                                      "Microphone: system audio.\n"
                                      "D-Bus audio not available - start QEMU with "
                                      "-audiodev dbus,id=snd0 -machine audiodev=snd0"));
    } else if (m_actAudioIn->isChecked()) {
        m_indAudioIn->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "Microphone forwarding active - click to mute"));
    } else {
        m_indAudioIn->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Microphone muted - click to unmute"));
    }

    // Removable media
    m_indCdrom->setVisible(m_hasCdDrive);
    if (m_hasCdDrive) {
        if (m_hasIso) {
            m_indCdrom->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "CD/DVD: %1", m_isoName));
        } else {
            m_indCdrom->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "CD/DVD drive empty - click to insert an image"));
        }
    }

    m_indFloppy->setVisible(m_hasFloppyDrive);
    if (m_hasFloppyDrive) {
        if (m_hasFloppy) {
            m_indFloppy->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "Floppy: %1", m_floppyName));
        } else {
            m_indFloppy->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Floppy drive empty - click to insert an image"));
        }
    }

    // Clipboard. Emblem convention: down = towards the host, up = towards the
    // guest; bidirectional needs no arrow. Dimmed while kemu-agent cannot
    // carry it.
    QString clipEmblem;
    QString clipText;
    switch (m_clipDirection) {
    case ClipboardDirection::Off:
        break;
    case ClipboardDirection::ToHost:
        clipEmblem = u"go-down"_s;
        clipText = i18nc("@info:tooltip", "Clipboard: guest to host");
        break;
    case ClipboardDirection::ToGuest:
        clipEmblem = u"go-up"_s;
        clipText = i18nc("@info:tooltip", "Clipboard: host to guest");
        break;
    case ClipboardDirection::Both:
        clipText = i18nc("@info:tooltip", "Clipboard: bidirectional");
        break;
    }
    updateKemuAgentIndicator();
    updateGraphicsIndicator();
    const ClipboardMenuState clipState = clipboardMenuState(m_kemuAgent, m_kemuAgentUnsupported.isEmpty());
    updateClipboardMenu(clipState);
    if (const QString unavailable = clipboardUnavailableReason(clipState); !unavailable.isEmpty()) {
        m_indClipboard->setStatus(StatusIndicator::Unavailable, unavailable);
    } else if (m_clipDirection == ClipboardDirection::Off) {
        m_indClipboard->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Clipboard sharing off - click to change"));
    } else if (clipState.agent == ClipboardMenuState::Agent::Away) {
        m_indClipboard->setStatus(StatusIndicator::Inactive,
                                  i18nc("@info:tooltip %2 says what kemu-agent is doing", "%1\n%2", clipText, kemuAgentAwayText()),
                                  clipEmblem);
    } else if (clipState.agent == ClipboardMenuState::Agent::NoGuestClipboard) {
        m_indClipboard->setStatus(StatusIndicator::Inactive,
                                  i18nc("@info:tooltip", "%1\nkemu-agent cannot reach the clipboard of the guest session", clipText),
                                  clipEmblem);
    } else {
        const KemuAgentClient::AgentInfo info = m_kemuAgent->agentInfo();
        m_indClipboard->setStatus(StatusIndicator::Active,
                                  info.version.isEmpty() ? clipText : i18nc("@info:tooltip", "%1\nkemu-agent %2", clipText, info.version),
                                  clipEmblem);
    }

    // Network
    m_indNetwork->setVisible(m_hasNic);
    if (m_hasNic) {
        if (m_prefs.networkLinkUp) {
            m_indNetwork->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "%1 - cable plugged in", m_nicLabel));
        } else {
            m_indNetwork->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "%1 - cable unplugged", m_nicLabel));
        }
    }

    // USB. The menu fills itself on aboutToShow; the indicator only needs
    // the count MainWindow hands us.
    m_indUsb->setVisible(m_hasUsbController);
    if (m_hasUsbController) {
        if (m_usbAttached > 0) {
            m_indUsb->setStatus(StatusIndicator::Active, i18ncp("@info:tooltip", "%1 USB device attached", "%1 USB devices attached", m_usbAttached));
        } else {
            m_indUsb->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "No USB devices attached - click to attach"));
        }
    }
}

void DbusViewerWindow::popupIndicatorMenu(StatusIndicator *indicator, QMenu *menu)
{
    if (!indicator || !menu) {
        return;
    }

    // Open upwards: the indicator sits at the bottom edge of the window.
    const QSize hint = menu->sizeHint();
    menu->popup(indicator->mapToGlobal(QPoint(indicator->width() / 2 - hint.width() / 2, -hint.height())));
}

void DbusViewerWindow::showOsd(const QString &text, int holdMs)
{
    if (m_osd) {
        m_osd->showMessage(text, holdMs);
    }
}

// =============================================================================
// Slots: View
// =============================================================================

void DbusViewerWindow::onToggleFullscreen(bool checked)
{
    if (checked) {
        showFullScreen();
    } else {
        showNormal();
    }
    Q_EMIT inhibitStateChanged();
}

void DbusViewerWindow::onToggleStatusBar(bool shown)
{
    setStatusBarShown(shown);
    Q_EMIT statusBarShownChanged(shown);
}

void DbusViewerWindow::setStatusBarShown(bool shown)
{
    m_statusBarShown = shown;
    {
        QSignalBlocker blocker(m_actShowStatusBar);
        m_actShowStatusBar->setChecked(shown);
    }
    // Fullscreen hides it either way and restores this choice on leaving.
    if (isFullScreen())
        return;
    // The window makes up for the bar instead of the guest.
    const bool exact = m_prefs.resizeGuest && m_fittedScale == 1.0 && !isMaximized();
    statusBar()->setVisible(shown);
    if (isVisible() && exact)
        followGuest();
    else if (isVisible())
        updateWindowAndDisplaySize();
}

void DbusViewerWindow::onZoomIn()
{
    m_scale += 0.25f;
    if (m_scale > 5.0f) {
        m_scale = 5.0f; // Cap zoom level to prevent excessive sizes
    }
    updateWindowAndDisplaySize();
}

void DbusViewerWindow::onZoomOut()
{
    m_scale -= 0.25f;
    if (m_scale < 0.5f) {
        m_scale = 0.5f; // Minimum zoom level
    }
    updateWindowAndDisplaySize();
}

void DbusViewerWindow::onZoomReset()
{
    if (m_scanoutSize.isEmpty()) {
        statusBar()->showMessage(i18n("Guest display size not known yet"), 3000);
        return;
    }
    m_scale = 1.0f;

    const bool wasFullscreen = isFullScreen();
    const bool wasMaximized = isMaximized();
    if (wasFullscreen) {
        // Triggers toggled() -> onToggleFullscreen(false) -> showNormal().
        m_actFullscreen->setChecked(false);
    } else if (wasMaximized) {
        showNormal();
    }

    auto fit = [this] {
        if (m_prefs.resizeGuest) {
            m_sizeMatcher->setWindowChosen(false);
            m_prefs.windowSize = {};
            m_prefs.windowMaximized = false;
            Q_EMIT devicePrefsChanged(m_prefs);
        }
        fitWindowToContent(true);
    };
    if (wasFullscreen || wasMaximized) {
        // After the compositor has restored the window's own size.
        QTimer::singleShot(100, this, fit);
    } else {
        fit();
    }
}

void DbusViewerWindow::onToggleResizeGuest(bool enabled)
{
    // A window the user sized or zoomed is the size to go by.
    if (enabled && (size() != m_lastWindowSize || m_scale != 1.0))
        m_sizeMatcher->setWindowChosen(true);
    m_scale = 1.0;
    m_prefs.resizeGuest = enabled;
    updateViewActions();
    m_lastWindowSize = {}; // force a resize on the next update
    updateWindowAndDisplaySize();
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::setGuestResizeSupported(bool supported)
{
    m_sizeMatcher->setGuestCanFollow(supported);
}

// Guests leave their other displays in place when one is resized, so they
// would overlap. They also bring back the positions of the last time, which
// fit the initial resolution.
void DbusViewerWindow::setSeveralDisplays(bool several)
{
    if (m_severalDisplays == several || (several && !m_sizeMatcher->guestCanFollow()))
        return;
    m_severalDisplays = several;
    if (several) {
        m_sizeMatcher->pinGuest(Utils::defaultDisplayResolution());
    } else {
        if (m_prefs.resizeGuest && (isFullScreen() || isMaximized()))
            m_sizeMatcher->setWindowChosen(true);
        m_sizeMatcher->setGuestCanFollow(true);
    }
    updateResolutionToolTip();
}

void DbusViewerWindow::guestRestarted()
{
    m_sizeMatcher->guestRestarted();
}

void DbusViewerWindow::onRoomChanged()
{
    auto reason = SizeMatcher::Reason::Other;
    if (!isFullScreen() && !isMaximized()) {
        if (size() == m_fittedWindow && m_scanoutSize == m_fittedGuest)
            reason = SizeMatcher::Reason::Fitted;
        else if (m_sizedByCompositor.hasExpired())
            reason = SizeMatcher::Reason::User;
    }
    m_sizeMatcher->setWindowSize(availableDisplaySize(), reason);
    if (m_prefs.resizeGuest)
        fitContentToWindow();
}

// The window changes its state, or moves to a screen with another scale.
void DbusViewerWindow::sizedByCompositor()
{
    if (!m_activatedOnce)
        return;
    m_sizedByCompositor.setRemainingTime(500);
    // A guest that can follow does so, and has to follow back later.
    if (m_prefs.resizeGuest && m_sizeMatcher->guestCanFollow())
        m_sizeMatcher->setWindowChosen(true);
}

void DbusViewerWindow::followGuest()
{
    if (!isFullScreen() && !isMaximized())
        fitWindowToContent(true);
}

void DbusViewerWindow::rememberWindow()
{
    // Fullscreen is no size to open the next viewer with.
    if (isFullScreen())
        return;
    const QSize window = isMaximized() ? m_prefs.windowSize : size();
    if (m_prefs.windowSize == window && m_prefs.windowMaximized == isMaximized())
        return;
    m_prefs.windowSize = window;
    m_prefs.windowMaximized = isMaximized();
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::onGuestNotFollowed(const QSize &wanted, const QSize &guest)
{
    // Until the guest changes its resolution.
    m_lblResolution->setToolTip(i18nc("@info:tooltip",
                                      "Scaled, because the guest stays at %1 × %2 instead of %3 × %4. Its display driver or its own display settings may "
                                      "not follow the window.",
                                      guest.width(),
                                      guest.height(),
                                      wanted.width(),
                                      wanted.height()));
}

// =============================================================================
// Slots: Audio
// =============================================================================
// GDBus registration with QEMU is one-time and persists.
// The toggle controls our mute layer: when muted, Write() data is
// discarded (output) or Read() returns silence (input).

void DbusViewerWindow::onToggleAudioOut(bool checked)
{
    if (m_audioOut) {
        m_audioOut->setMuted(!checked);
        qCDebug(KEMU_DBUSDISPLAY) << "Audio output:" << (checked ? "ON" : "MUTED");
    }
    m_prefs.audioOut = checked;
    updateStatusBar();
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::onToggleAudioIn(bool checked)
{
    if (m_audioIn) {
        m_audioIn->setMuted(!checked);
        qCDebug(KEMU_DBUSDISPLAY) << "Audio input:" << (checked ? "ON" : "MUTED");
    }
    m_prefs.audioIn = checked;
    updateStatusBar();
    Q_EMIT devicePrefsChanged(m_prefs);
}

// =============================================================================
// Slots: Network
// =============================================================================

void DbusViewerWindow::onToggleNetworkLink(bool checked)
{
    // Re-enabled by setNetworkLinkState() once QMP has answered.
    m_actNetworkLink->setEnabled(false);
    Q_EMIT networkLinkChangeRequested(checked);
}

// =============================================================================
// Slots: Clipboard
// =============================================================================

void DbusViewerWindow::onClipboardOff()
{
    teardownClipboard();
    m_clipDirection = ClipboardDirection::Off;
    m_prefs.clipboard = ClipboardDirection::Off;
    updateStatusBar();
    statusBar()->showMessage(i18n("Clipboard disabled"), 3000);
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::onClipboardToHost()
{
    setupClipboard(ClipboardDirection::ToHost);
}

void DbusViewerWindow::onClipboardToGuest()
{
    setupClipboard(ClipboardDirection::ToGuest);
}

void DbusViewerWindow::onClipboardBoth()
{
    setupClipboard(ClipboardDirection::Both);
}

void DbusViewerWindow::setupClipboard(ClipboardDirection dir)
{
    m_clipDirection = dir;
    m_prefs.clipboard = dir;
    Q_EMIT devicePrefsChanged(m_prefs);

    if (m_clipboard) {
        m_clipboard->setDirection(dir);
    } else {
        m_clipboard = new AgentClipboard(dir, this);
        // Before setAgent(): it offers the host content right away.
        m_clipboard->setFilterPasswords(m_prefs.clipboardFilterPasswords);
        m_clipboard->setSharePrimary(m_prefs.clipboardPrimary);
        m_clipboard->setFilesLimit(quint64(m_prefs.clipboardFilesLimitMiB) * 1024 * 1024);
        m_clipboard->setShareFiles(m_prefs.clipboardFiles);
        m_clipboard->setAgent(m_kemuAgent);
    }

    QString dirStr;
    switch (dir) {
    case ClipboardDirection::ToHost:
        dirStr = i18n("Guest -> Host");
        break;
    case ClipboardDirection::ToGuest:
        dirStr = i18n("Host -> Guest");
        break;
    case ClipboardDirection::Both:
        dirStr = i18n("<-> Bidirectional");
        break;
    default:
        break;
    }
    const ClipboardMenuState clipState = clipboardMenuState(m_kemuAgent, m_kemuAgentUnsupported.isEmpty());
    if (const QString unavailable = clipboardUnavailableReason(clipState); !unavailable.isEmpty())
        statusBar()->showMessage(unavailable, 5000);
    else if (clipState.agent == ClipboardMenuState::Agent::Away)
        statusBar()->showMessage(i18n("Clipboard enabled: %1 - waiting for kemu-agent in the guest", dirStr), 5000);
    else
        statusBar()->showMessage(i18n("Clipboard enabled: %1", dirStr), 3000);

    updateStatusBar();
}

void DbusViewerWindow::onToggleClipboardFilterPasswords(bool checked)
{
    m_prefs.clipboardFilterPasswords = checked;
    if (m_clipboard)
        m_clipboard->setFilterPasswords(checked);
    statusBar()->showMessage(checked ? i18n("Passwords stay on the host") : i18n("Passwords are shared with the guest"), 3000);
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::onToggleClipboardPrimary(bool checked)
{
    m_prefs.clipboardPrimary = checked;
    if (m_clipboard)
        m_clipboard->setSharePrimary(checked);
    statusBar()->showMessage(checked ? i18n("The selection is shared as well") : i18n("Only the clipboard is shared"), 3000);
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::onToggleClipboardFiles(bool checked)
{
    m_prefs.clipboardFiles = checked;
    m_clipFilesLimitMenu->setEnabled(checked && m_actClipFiles->isEnabled());
    if (m_clipboard)
        m_clipboard->setShareFiles(checked);
    if (!checked)
        statusBar()->showMessage(i18n("Files are not shared"), 3000);
    else if (m_clipDirection == ClipboardDirection::Off)
        statusBar()->showMessage(i18n("Files are shared once clipboard sharing is switched on"), 5000);
    else if (m_kemuAgent && m_kemuAgent->hasSession() && !m_kemuAgent->hasCapability(KemuAgentProtocol::Capability::ClipboardFiles))
        statusBar()->showMessage(i18n("The kemu-agent in the guest is too old to share files"), 5000);
    else
        statusBar()->showMessage(i18n("Copied files and folders are shared as well"), 3000);
    updateKemuAgentIndicator();
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::onClipboardFilesLimit(int limitMiB)
{
    m_prefs.clipboardFilesLimitMiB = limitMiB;
    if (m_clipboard)
        m_clipboard->setFilesLimit(quint64(limitMiB) * 1024 * 1024);
    Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::teardownClipboard()
{
    // Its destructor tells the agent that sharing stopped.
    delete m_clipboard;
    m_clipboard = nullptr;
}

void DbusViewerWindow::updateKemuAgentIndicator()
{
    if (!m_indKemuAgent)
        return;
    // Without a channel (no PCI bus) there is nothing to wait for, nor for a
    // guest system kemu-agent does not run on - unless one connects anyway.
    m_indKemuAgent->setVisible(m_kemuAgent && (m_kemuAgentUnsupported.isEmpty() || m_kemuAgent->hasSession()));
    if (!m_kemuAgent)
        return;

    switch (m_kemuAgent->status()) {
    case KemuAgentClient::Status::Waiting:
        m_indKemuAgent->setStatus(StatusIndicator::Inactive,
                                  i18nc("@info:tooltip",
                                        "KEMU agent: not running in the guest\n"
                                        "Install kemu-agent in Linux guests for clipboard sharing and exact pointer placement on several monitors "
                                        "(click here, or Devices → Insert kemu-agent CD Image)."));
        return;
    case KemuAgentClient::Status::Connecting:
        m_indKemuAgent->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "KEMU agent: connecting…"));
        return;
    case KemuAgentClient::Status::Unresponsive:
        m_indKemuAgent->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "KEMU agent: not responding"), u"dialog-warning"_s);
        return;
    case KemuAgentClient::Status::Connected:
        break;
    }

    const KemuAgentClient::AgentInfo info = m_kemuAgent->agentInfo();
    QStringList lines{info.version.isEmpty() ? i18nc("@info:tooltip", "KEMU agent connected")
                                             : i18nc("@info:tooltip", "KEMU agent %1 connected", info.version)};

    QStringList session;
    if (!info.sessionType.isEmpty())
        session << (info.sessionType == u"wayland"_s ? u"Wayland"_s : info.sessionType == u"x11"_s ? u"X11"_s : info.sessionType);
    if (!info.desktop.isEmpty())
        session << info.desktop;
    if (!info.osPrettyName.isEmpty() && !session.isEmpty())
        lines << i18nc("@info:tooltip guest OS, then session type and desktop", "Guest: %1 (%2)", info.osPrettyName, session.join(u", "_s));
    else if (!info.osPrettyName.isEmpty())
        lines << i18nc("@info:tooltip", "Guest: %1", info.osPrettyName);

    // What the agent can do in this session; a gap gets a warning emblem.
    QString emblem;
    const bool clipboard = m_kemuAgent->hasCapability(KemuAgentProtocol::Capability::Clipboard) && info.clipboardBackend != u"none"_s;
    if (clipboard) {
        lines << i18nc("@info:tooltip %1 is the clipboard backend in the guest", "Clipboard: available (%1)", info.clipboardBackend);
    } else {
        lines << i18nc("@info:tooltip", "Clipboard: no access in the guest session");
        emblem = u"dialog-warning"_s;
    }
    if (clipboard && !m_kemuAgent->hasCapability(KemuAgentProtocol::Capability::ClipboardFiles))
        lines << i18nc("@info:tooltip", "Files: not supported by this kemu-agent");
    else if (clipboard && m_prefs.clipboardFiles && m_clipDirection != ClipboardDirection::Off)
        lines << i18nc("@info:tooltip", "Files: shared, up to %1 MiB per copy", m_prefs.clipboardFilesLimitMiB);
    else if (clipboard)
        lines << i18nc("@info:tooltip", "Files: not shared");
    if (m_kemuAgent->hasCapability(KemuAgentProtocol::Capability::DisplayLayout)) {
        if (const auto layout = m_kemuAgent->layout()) {
            const int monitors = int(std::count_if(layout->outputs.cbegin(), layout->outputs.cend(), [](const KemuAgentProtocol::DisplayOutput &output) {
                return output.enabled;
            }));
            lines << i18ncp("@info:tooltip", "Monitor arrangement: %1 monitor reported", "Monitor arrangement: %1 monitors reported", monitors);
        } else {
            lines << i18nc("@info:tooltip", "Monitor arrangement: waiting for the first report");
        }
    }
    m_indKemuAgent->setStatus(StatusIndicator::Active, lines.join(u'\n'), emblem);
}

void DbusViewerWindow::setGraphicsRequest(const GraphicsRequest &request)
{
    m_graphicsRequest = request;
    updateGraphicsIndicator();
}

void DbusViewerWindow::updateGraphicsIndicator()
{
    if (!m_indGraphics)
        return;
    const GraphicsRequest &request = m_graphicsRequest;
    m_indGraphics->setVisible(request.acceleration);
    if (!request.acceleration)
        return;

    using OpenGl = GraphicsStatus::OpenGl;
    const auto guest = m_kemuAgent ? m_kemuAgent->guestGraphics() : std::nullopt;
    const GraphicsStatus status = evaluateGraphics(request, guest);
    QStringList lines{i18nc("@info:tooltip", "3D acceleration")};

    // What the guest uses, once kemu-agent has said so.
    if (guest) {
        switch (status.openGl) {
        case OpenGl::NativeContext:
            // The names of the edit dialog.
            lines << i18nc("@info:tooltip %1 is the guest's OpenGL renderer", "OpenGL: Native (%1)", status.renderer);
            break;
        case OpenGl::Zink:
            lines << i18nc("@info:tooltip %1 is the guest's OpenGL renderer", "OpenGL: on Vulkan (%1)", status.renderer);
            break;
        case OpenGl::Software:
            lines << i18nc("@info:tooltip %1 is the guest's OpenGL renderer", "OpenGL: software rendering (%1), the host GPU is not used", status.renderer);
            break;
        case OpenGl::Virgl: {
            // "virgl (Mesa Intel(R) …)" names the host GPU in brackets.
            const QString host = virglHostRenderer(status.renderer);
            lines << i18nc("@info:tooltip %1 is the host GPU's OpenGL renderer", "OpenGL: Universal (%1)", host.isEmpty() ? status.renderer : host);
            break;
        }
        case OpenGl::Other:
            lines << i18nc("@info:tooltip %1 is the guest's OpenGL renderer", "OpenGL: %1", status.renderer);
            break;
        case OpenGl::Unknown:
            lines << i18nc("@info:tooltip", "OpenGL: the guest could not create a context");
            break;
        }
    }

    if (request.hostBlobs) {
        const QString size = request.hostmemMb % 1024 == 0 ? i18nc("@info:tooltip size", "%1 GiB", request.hostmemMb / 1024)
                                                           : i18nc("@info:tooltip size", "%1 MiB", request.hostmemMb);
        lines << i18nc("@info:tooltip", "Direct GPU memory access: up to %1", size);
    }
    if (request.vulkan) {
        if (status.venusOffered == true)
            lines << i18nc("@info:tooltip", "Vulkan: Venus available");
        else if (status.venusOffered == false)
            lines << i18nc("@info:tooltip", "Vulkan: not offered by the host");
        else
            lines << i18nc("@info:tooltip", "Vulkan: Venus requested");
    }
    if (request.nativeContext && status.openGl != OpenGl::NativeContext) {
        if (status.nativeContextOffered == false)
            lines << i18nc("@info:tooltip", "Native: not offered by host (unsupported by virglrenderer or host GPU)");
        else if (status.nativeContextOffered == true && status.openGl == OpenGl::Virgl)
            lines << i18nc("@info:tooltip", "Native: offered, but guest uses Universal (requires Linux 6.14+ and Mesa with native context support)");
        else
            lines << i18nc("@info:tooltip", "Native: requested");
    }

    // Only kemu-agent can tell what the guest does with it.
    if (!guest && m_kemuAgentUnsupported.isEmpty()) {
        if (m_kemuAgent && m_kemuAgent->hasSession() && m_kemuAgent->hasCapability(KemuAgentProtocol::Capability::DisplayGraphics))
            lines << i18nc("@info:tooltip", "Waiting for kemu-agent…");
        else if (m_kemuAgent && m_kemuAgent->hasSession())
            lines << i18nc("@info:tooltip", "The installed kemu-agent is too old to report the guest's driver.");
        else
            lines << i18nc("@info:tooltip", "Driver information becomes available once kemu-agent is running in the guest.");
    }

    const auto state = status.openGl == OpenGl::Software ? StatusIndicator::Inactive : StatusIndicator::Active;
    m_indGraphics->setStatus(state, lines.join(u'\n'), status.warning ? u"dialog-warning"_s : QString());
}

void DbusViewerWindow::setKemuAgent(KemuAgentClient *agent)
{
    if (m_kemuAgent)
        m_kemuAgent->disconnect(this);
    m_kemuAgent = agent;
    if (m_clipboard)
        m_clipboard->setAgent(agent);
    if (agent) {
        // The indicator tells whether the agent can carry the clipboard.
        connect(agent, &KemuAgentClient::statusChanged, this, &DbusViewerWindow::updateStatusBar);
        connect(agent, &KemuAgentClient::agentInfoChanged, this, &DbusViewerWindow::updateStatusBar);
        connect(agent, &KemuAgentClient::sessionStarted, this, &DbusViewerWindow::updateStatusBar);
        connect(agent, &KemuAgentClient::sessionEnded, this, &DbusViewerWindow::updateStatusBar);
        connect(agent, &KemuAgentClient::layoutChanged, this, &DbusViewerWindow::updateKemuAgentIndicator);
        connect(agent, &KemuAgentClient::guestGraphicsChanged, this, &DbusViewerWindow::updateGraphicsIndicator);
    }
    updateStatusBar();
}

void DbusViewerWindow::setKemuAgentUnsupported(const QString &reason)
{
    m_kemuAgentUnsupported = reason;
    updateStatusBar();
}

void DbusViewerWindow::setAgentMediumUnavailable(const QString &reason)
{
    m_actInsertAgentMedium->setEnabled(reason.isEmpty());
    m_actInsertAgentMedium->setToolTip(reason.isEmpty() ? m_actInsertAgentMedium->statusTip() : reason);
}

QString DbusViewerWindow::clipboardUnavailableReason(const ClipboardMenuState &state) const
{
    switch (state.agent) {
    case ClipboardMenuState::Agent::NoChannel:
        return i18nc("@info:tooltip", "Clipboard sharing is not available for this machine type");
    case ClipboardMenuState::Agent::UnsupportedGuest:
        return m_kemuAgentUnsupported;
    case ClipboardMenuState::Agent::Away:
    case ClipboardMenuState::Agent::NoGuestClipboard:
    case ClipboardMenuState::Agent::Ready:
        break;
    }
    return {};
}

QString DbusViewerWindow::kemuAgentAwayText() const
{
    if (m_kemuAgent && m_kemuAgent->status() == KemuAgentClient::Status::Unresponsive)
        return i18nc("@info", "kemu-agent in the guest is not responding");
    return i18nc("@info", "Waiting for kemu-agent in the guest");
}

void DbusViewerWindow::updateClipboardMenu(const ClipboardMenuState &state)
{
    using Agent = ClipboardMenuState::Agent;
    if (!m_clipMenu)
        return;

    // Nothing to set: the whole menu is off, also behind the indicator.
    const QString unavailable = clipboardUnavailableReason(state);
    const bool available = unavailable.isEmpty();
    m_clipMenu->setEnabled(available);
    m_clipMenu->menuAction()->setToolTip(unavailable);
    if (m_indClipboard)
        m_indClipboard->setPopupMenu(available ? m_clipMenu : nullptr);

    // While the agent is away, which mostly means a Linux guest without
    // it, the settings are off like everything else that does not work; the
    // kemu-agent indicator says why and offers the agent. A running agent
    // without the guest's clipboard is rarer: the first line says so.
    const bool hint = state.agent == Agent::NoGuestClipboard;
    m_actClipHint->setText(hint ? i18nc("@info", "kemu-agent cannot reach the clipboard of the guest session") : QString());
    m_actClipHint->setVisible(hint);
    m_clipHintSeparator->setVisible(hint);

    // What is known not to work is off and says why; the setting stays as
    // it was and applies again with an agent that can.
    const bool directions = available && state.agent == Agent::Ready;
    for (QAction *action : {m_actClipOff, m_actClipToHost, m_actClipToGuest, m_actClipBoth, m_actClipFilterPasswords})
        action->setEnabled(directions);

    const auto offer = [](QAction *action, bool enabled, const QString &reason) {
        action->setEnabled(enabled);
        action->setToolTip(enabled ? QString() : reason);
    };
    const bool hostSelection = QGuiApplication::clipboard()->supportsSelection();
    QString noSelection;
    if (!hostSelection)
        noSelection = i18nc("@info:tooltip", "The host desktop has no selection clipboard");
    else if (!state.guestSelection)
        noSelection = i18nc("@info:tooltip", "The guest session has no selection clipboard");
    offer(m_actClipPrimary, directions && hostSelection && state.guestSelection, noSelection);
    offer(m_actClipFiles,
          directions && state.guestFiles,
          state.guestFiles ? QString() : i18nc("@info:tooltip", "The kemu-agent in the guest is too old to share files"));
    m_clipFilesLimitMenu->setEnabled(m_actClipFiles->isEnabled() && m_prefs.clipboardFiles);
}

void DbusViewerWindow::setSuspended(bool suspended)
{
    if (m_suspended == suspended)
        return;
    m_suspended = suspended;

    if (m_display)
        m_display->setDimmed(suspended);

    if (suspended) {
        // Sticky message (timeout 0). Cleared explicitly when we resume.
        statusBar()->showMessage(i18n("VM suspended - saving state…"));
    } else {
        statusBar()->clearMessage();
    }

    if (m_actNetworkLink)
        m_actNetworkLink->setEnabled(m_hasNic && !suspended);
}

void DbusViewerWindow::setShutdownHostWithGuest(bool armed, bool available, const QString &unavailableReason)
{
    QSignalBlocker block(m_actShutdownHost);
    m_actShutdownHost->setChecked(armed && available);
    m_actShutdownHost->setEnabled(available);
    m_actShutdownHost->setToolTip(unavailableReason);
}

// =============================================================================
// Slots: Scanout
// =============================================================================

void DbusViewerWindow::onScanoutChanged(int width, int height)
{
    if (width > 0 && height > 0) {
        // Only on a real change: QEMU repeats the scanout on every mode probe.
        if (m_scanoutSize != QSize(width, height)) {
            m_scanoutSize = {width, height};
            m_lblResolution->setText(u"%1 × %2"_s.arg(width).arg(height));
            updateResolutionToolTip();
            m_sizeMatcher->setGuestSize(m_scanoutSize);
            updateWindowAndDisplaySize();
        }
    } else {
        m_scanoutSize = {};
        m_lblResolution->setText(u"–"_s);
        updateResolutionToolTip();
    }
}

void DbusViewerWindow::updateResolutionToolTip()
{
    QString text = i18nc("@info:tooltip", "Resolution reported by the guest");
    if (m_scanoutSize.isEmpty())
        text = i18nc("@info:tooltip", "No display output from the guest");
    else if (m_severalDisplays)
        text = i18nc("@info:tooltip", "Resolution reported by the guest. It does not follow the window while further displays are open.");
    m_lblResolution->setToolTip(text);
}

// =============================================================================
// About Dialog
// =============================================================================

void DbusViewerWindow::onAbout()
{
    auto *dialog = new KAboutApplicationDialog(KAboutData::applicationData(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void DbusViewerWindow::updateMouseStatus()
{
    if (!m_indMouse) {
        return;
    }

    if (!m_display->isGuestAbsolute() && !m_display->isPointerCaptureSupported()) {
        m_indMouse->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Relative pointer - capture requires a Wayland session"), u"object-locked"_s);
        return;
    }

    if (m_display->isPointerCaptured()) {
        m_indMouse->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "Pointer captured - press Ctrl+Alt+G to release"), u"object-locked"_s);
        return;
    }

    if (m_display->isGuestAbsolute()) {
        // Across several displays only the guest knows how they are arranged.
        QString tip = i18nc("@info:tooltip", "Absolute pointer - host and guest cursor are synced");
        if (m_layoutFromAgent)
            tip = i18nc("@info:tooltip", "Absolute pointer - the monitor arrangement is reported by kemu-agent");
        else if (!m_subDisplayActions.isEmpty())
            tip = i18nc("@info:tooltip", "Absolute pointer - the monitor arrangement is estimated. Install kemu-agent in the guest for exact placement.");
        m_indMouse->setStatus(StatusIndicator::Active, tip);
    } else {
        m_indMouse->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Pointer released - click into the display to capture"));
    }
}

void DbusViewerWindow::onPointerCaptureChanged(bool active)
{
    const bool wasChecked = m_actGrabMouse && m_actGrabMouse->isChecked();

    if (m_actGrabMouse) {
        QSignalBlocker block(m_actGrabMouse);
        m_actGrabMouse->setChecked(active);
    }

    if (active) {
        showOsd(i18nc("@info:status", "Pointer captured - press Ctrl+Alt+G to release"), 3000);
    } else if (wasChecked) {
        // Only report a release if we were actually holding the pointer.
        showOsd(i18nc("@info:status", "Pointer released"), 1500);
    } else {
        showOsd(i18nc("@info:status", "Pointer capture is not available"), 2500);
    }

    updateMouseStatus();
    Q_EMIT inhibitStateChanged();
}

void DbusViewerWindow::onKeyboardShortcutsInhibitSupportedChanged(bool supported)
{
    if (supported) {
        m_actKeyboardShortcutsInhibit->setEnabled(true);
        m_actKeyboardShortcutsInhibit->setToolTip(QString());
        m_indKeyboardShortcutsInhibit->setVisible(true);
    } else {
        m_actKeyboardShortcutsInhibit->setEnabled(false);
        m_actKeyboardShortcutsInhibit->setToolTip(i18nc("@info:tooltip", "Requires keyboard-shortcuts-inhibit-unstable-v1 Wayland protocol"));
        m_indKeyboardShortcutsInhibit->setVisible(false);
    }
}

void DbusViewerWindow::onKeyboardShortcutsInhibitStateChanged()
{
    if (!m_keyboardShortcutsInhibit->hasInhibitor()) {
        m_actKeyboardShortcutsInhibit->setChecked(false);
        m_indKeyboardShortcutsInhibit->setIconNames(u"input-keyboard"_s, u"input-keyboard"_s);
        m_indKeyboardShortcutsInhibit->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "Global keyboard shortcuts inhibition OFF"));
    } else {
        m_actKeyboardShortcutsInhibit->setChecked(true);
        if (m_keyboardShortcutsInhibit->isInhibitorActive()) {
            m_indKeyboardShortcutsInhibit->setIconNames(u"input-keyboard"_s, u"input-keyboard"_s);
            m_indKeyboardShortcutsInhibit->setStatus(StatusIndicator::Active, i18nc("@info:tooltip", "Global keyboard shortcuts inhibition ON"));
        } else {
            m_indKeyboardShortcutsInhibit->setIconNames(u"action-unavailable-symbolic"_s, u"input-keyboard"_s);
            m_indKeyboardShortcutsInhibit->setStatus(StatusIndicator::Active,
                                                     i18nc("@info:tooltip", "Global keyboard shortcuts inhibition temporarily disabled in the compositor"));
        }
    }
}

// =============================================================================
// Close Event
// =============================================================================

void DbusViewerWindow::closeEvent(QCloseEvent *event)
{
    teardownClipboard();
    Q_EMIT viewerClosed();
    event->accept();
}

// =============================================================================
// Change Event
// =============================================================================

void DbusViewerWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::WindowStateChange) {
        const auto *stateEvent = static_cast<QWindowStateChangeEvent *>(event);
        const bool wasFullscreen = stateEvent->oldState() & Qt::WindowFullScreen;
        sizedByCompositor();

        if (windowState() & Qt::WindowFullScreen) {
            menuBar()->hide();
            statusBar()->hide();
            {
                QSignalBlocker block(m_actFullscreen);
                m_actFullscreen->setChecked(true);
            }

            // Covers the window manager's own fullscreen path too, not just
            // our action. Skipped when only an unrelated state bit changed,
            // for example on restore from minimised.
            if (!wasFullscreen) {
                showFullscreenHint();
            }

            auto doResize = [this]() {
                updateWindowAndDisplaySize();
            };
            QTimer::singleShot(100, this, doResize); // context object: cancels on destruction
        } else {
            menuBar()->show();
            statusBar()->setVisible(m_statusBarShown);
            {
                QSignalBlocker block(m_actFullscreen);
                m_actFullscreen->setChecked(false);
            }
            updateWindowAndDisplaySize();
            // The compositor restores the former size, which may be that of
            // another resolution.
            QTimer::singleShot(100, this, [this] {
                if (m_prefs.resizeGuest && !m_sizeMatcher->isWindowChosen())
                    followGuest();
            });
        }
        Q_EMIT inhibitStateChanged();
    }

    if (event->type() == QEvent::ActivationChange && isActiveWindow() && !m_activatedOnce) {
        m_activatedOnce = true;
        // A viewer opened for a running guest gets the resolution right
        // after show(). The compositor activates the new window a moment
        // later, and the configure that does so can carry the size the
        // window was mapped with, undoing a fit made before. Fit once more
        // after the first activation. A guest that is still booting sends
        // its resolution later anyway, so nothing changes for it.
        QTimer::singleShot(0, this, [this] {
            if (m_scanoutSize.isEmpty()) {
                return;
            }
            m_lastWindowSize = {}; // apply even if the target is unchanged
            updateWindowAndDisplaySize();
        });
        m_sizedByCompositor.setRemainingTime(500);
    }

    QWidget::changeEvent(event); // Always call the base class implementation
}

void DbusViewerWindow::resizeEvent(QResizeEvent *event)
{
    if (contentFollowsWindow()) {
        fitContentToWindow();
    }
    QWidget::resizeEvent(event);
}

bool DbusViewerWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_scrollArea && event->type() == QEvent::Resize)
        onRoomChanged();
    return QMainWindow::eventFilter(watched, event);
}

bool DbusViewerWindow::event(QEvent *event)
{
    const bool result = QMainWindow::event(event);
    // Moved to a screen with another scale factor: a fitted image needs a
    // new scale. A window that follows the display keeps its size here;
    // resizing it could push it back and forth between the two screens.
    if (event->type() == QEvent::DevicePixelRatioChange) {
        m_fittedWindow = {};
        sizedByCompositor();
        onRoomChanged();
        if (contentFollowsWindow())
            fitContentToWindow();
    }
    return result;
}

// =============================================================================
// Public Method: Set clipboard mode (e.g., from CLI)
// =============================================================================

void DbusViewerWindow::setClipboardMode(ClipboardDirection dir)
{
    switch (dir) {
    case ClipboardDirection::Off:
        m_actClipOff->setChecked(true);
        onClipboardOff();
        break;
    case ClipboardDirection::ToHost:
        m_actClipToHost->setChecked(true);
        onClipboardToHost();
        break;
    case ClipboardDirection::ToGuest:
        m_actClipToGuest->setChecked(true);
        onClipboardToGuest();
        break;
    case ClipboardDirection::Both:
        m_actClipBoth->setChecked(true);
        onClipboardBoth();
        break;
    }
}

// =============================================================================
// QEMU Termination
// =============================================================================
void DbusViewerWindow::onQemuDisconnected()
{
    // The listeners have already stopped their own dispatching.
    // Delayed close – we might still be inside a GLib callback.
    // Calling close() directly would destroy Qt widgets from within a GLib stack
    // frame.
    QTimer::singleShot(0, this, &QWidget::close);
}

// =============================================================================
// Subsequent Audio Activation (asynchronous)
// =============================================================================

void DbusViewerWindow::audioOutReady()
{
    m_audioOutConnected = true;
    m_actAudioOut->setEnabled(true);

    if (m_audioOut)
        m_audioOut->setMuted(!m_prefs.audioOut);
    m_actAudioOut->setChecked(m_prefs.audioOut);

    m_actAudioOut->setStatusTip(i18n("Toggle audio output (playback)"));

    updateStatusBar();
    statusBar()->showMessage(i18n("Audio output connected"), 3000);
    qCDebug(KEMU_DBUSDISPLAY) << "DbusViewerWindow: Audio output activated subsequently";
}

void DbusViewerWindow::audioInReady()
{
    m_audioInConnected = true;
    m_actAudioIn->setEnabled(true);

    if (m_audioIn)
        m_audioIn->setMuted(!m_prefs.audioIn);
    m_actAudioIn->setChecked(m_prefs.audioIn);

    m_actAudioIn->setStatusTip(i18n("Toggle audio input (microphone)"));

    updateStatusBar();
    statusBar()->showMessage(i18n("Audio input connected"), 3000);
    qCDebug(KEMU_DBUSDISPLAY) << "DbusViewerWindow: Audio input activated subsequently";
}

void DbusViewerWindow::setMediaState(bool hasIso, const QString &isoName, bool hasFloppy, const QString &floppyName)
{
    m_hasIso = hasIso;
    m_isoName = isoName;
    m_hasFloppy = hasFloppy;
    m_floppyName = floppyName;

    if (m_actEjectIso)
        m_actEjectIso->setEnabled(hasIso);
    if (m_actEjectFloppy)
        m_actEjectFloppy->setEnabled(hasFloppy);

    updateStatusBar();
}

void DbusViewerWindow::setDriveAvailability(bool hasCdDrive, bool hasFloppyDrive)
{
    m_hasCdDrive = hasCdDrive;
    m_hasFloppyDrive = hasFloppyDrive;
    updateStatusBar();
}

void DbusViewerWindow::setGuestAgentState(const GuestAgentView &view)
{
    m_guestAgent = view;
    if (!m_indGuestAgent)
        return;

    m_indGuestAgent->setVisible(view.state != GuestAgentView::State::Absent);
    switch (view.state) {
    case GuestAgentView::State::Absent:
        break;
    case GuestAgentView::State::Waiting:
        m_indGuestAgent->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "QEMU guest agent: not running in the guest"));
        break;
    case GuestAgentView::State::Connecting:
        m_indGuestAgent->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "QEMU guest agent: connecting…"));
        break;
    case GuestAgentView::State::Unresponsive:
        m_indGuestAgent->setStatus(StatusIndicator::Inactive, i18nc("@info:tooltip", "QEMU guest agent: not responding"), u"dialog-warning"_s);
        break;
    case GuestAgentView::State::Connected: {
        QStringList lines{view.version.isEmpty() ? i18nc("@info:tooltip", "QEMU guest agent connected")
                                                 : i18nc("@info:tooltip", "QEMU guest agent %1 connected", view.version)};
        if (!view.hostName.isEmpty())
            lines << i18nc("@info:tooltip", "Host name: %1", view.hostName);
        if (!view.osName.isEmpty())
            lines << i18nc("@info:tooltip", "Operating system: %1", view.osName);
        if (!view.addresses.isEmpty()) {
            lines << i18ncp("@info:tooltip", "Address: %2", "Addresses: %2", view.addresses.size(), view.addresses.join(u", "_s));
            lines << i18nc("@info:tooltip", "Click to copy %1", view.addresses.first());
        }
        m_indGuestAgent->setStatus(StatusIndicator::Active, lines.join(u'\n'));
        break;
    }
    }
}

void DbusViewerWindow::setNetworkState(const QString &nicLabel, bool linkUp)
{
    m_nicLabel = nicLabel;
    m_hasNic = !nicLabel.isEmpty();
    m_prefs.networkLinkUp = linkUp;

    if (m_actNetworkLink) {
        QSignalBlocker block(m_actNetworkLink);
        m_actNetworkLink->setVisible(m_hasNic);
        m_actNetworkLink->setChecked(m_hasNic && linkUp);
        m_actNetworkLink->setEnabled(m_hasNic && !m_suspended);
    }

    updateStatusBar();
}

void DbusViewerWindow::setNetworkLinkState(bool up, bool persist)
{
    m_prefs.networkLinkUp = up;

    if (m_actNetworkLink) {
        QSignalBlocker block(m_actNetworkLink); // a revert must not re-fire the request
        m_actNetworkLink->setChecked(up);
        m_actNetworkLink->setEnabled(m_hasNic && !m_suspended);
    }

    updateStatusBar();
    if (persist)
        Q_EMIT devicePrefsChanged(m_prefs);
}

void DbusViewerWindow::setUsbState(int attachedCount)
{
    m_usbAttached = attachedCount;
    updateStatusBar();
}

bool DbusViewerWindow::contentFollowsWindow() const
{
    // Fullscreen and maximized always scale the content to fit the window,
    // because that's probably why the user entered these modes.
    return (m_prefs.resizeGuest && m_sizeMatcher->isWindowChosen()) || isFullScreen() || isMaximized();
}

void DbusViewerWindow::updateWindowAndDisplaySize()
{
    if (contentFollowsWindow()) {
        fitContentToWindow();
    } else {
        fitWindowToContent(false);
    }
}

QSizeF DbusViewerWindow::availableDisplaySize() const
{
    // Inside the scroll area's frame, including the room of scroll bars
    // that go away once the image fits.
    return QSizeF(m_scrollArea->contentsRect().size()) * devicePixelRatio();
}

void DbusViewerWindow::fitContentToWindow()
{
    if (m_scanoutSize.isEmpty())
        return; // no scanout yet (or display disabled) - nothing to fit
    const QSizeF availableSize = availableDisplaySize();
    qreal scale = qMin(availableSize.width() / m_scanoutSize.width(), availableSize.height() / m_scanoutSize.height());
    // Pixel by pixel, with a narrow border at most.
    if (SizeMatcher::isClose(availableSize, m_scanoutSize))
        scale = 1.0;
    qCDebug(KEMU_DBUSDISPLAY) << "DbusViewerWindow::fitContentToWindow" << availableSize << m_scanoutSize << scale;
    m_display->setScale(scale);
    m_fittedScale = scale;
    m_actZoomReset->setEnabled(!m_prefs.resizeGuest || scale != 1.0);
}

void DbusViewerWindow::fitWindowToContent(bool force)
{
    m_display->setScale(m_scale);

    const QSize bars(0, (menuBar()->isVisible() ? menuBar()->height() : 0) + (statusBar()->isVisible() ? statusBar()->height() : 0));
    QSize windowSize = m_display->size().expandedTo({720, 0}) + bars; // Leave room for the status bar

    if (m_prefs.resizeGuest) {
        // Too large for the screen, the image gets scaled anyway: leave room
        // for the title bar and panels.
        const QSize available = screen()->availableSize();
        if (windowSize != windowSize.boundedTo(available))
            windowSize = m_display->size().scaled(available * 0.9 - bars, Qt::KeepAspectRatio) + bars;
        m_fittedWindow = windowSize;
        m_fittedGuest = m_scanoutSize;
    }

    // Only resize if the target size actually changes: a tiling window manager
    // is not fought, and a window the user resized keeps its scroll bars until
    // the guest changes its resolution.
    if (force || windowSize != m_lastWindowSize) {
        resize(windowSize);
        m_lastWindowSize = windowSize;
    }
    if (m_prefs.resizeGuest)
        fitContentToWindow();
}

void DbusViewerWindow::updateViewActions()
{
    const bool match = m_prefs.resizeGuest;
    m_sizeMatcher->setEnabled(match);
    m_scrollArea->setHorizontalScrollBarPolicy(match ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_scrollArea->setVerticalScrollBarPolicy(match ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_actZoomIn->setEnabled(!match);
    m_actZoomOut->setEnabled(!match);
    m_actZoomReset->setEnabled(!match || m_fittedScale != 1.0);
}

void DbusViewerWindow::showFullscreenHint()
{
    // Read the key off the action: the hint exists only to name it, so it
    // must not be able to go stale.
    const QString key = m_actFullscreen->shortcut().toString(QKeySequence::NativeText);
    if (key.isEmpty()) {
        return;
    }

    showOsd(i18nc("@info:status", "Press %1 to leave fullscreen", key), 3500);
}

bool DbusViewerWindow::setKeyboardShortcutsInhibited(bool inhibit)
{
    if (!(m_keyboardShortcutsInhibit && m_keyboardShortcutsInhibit->isSupported())) {
        return false;
    }
    if (m_keyboardShortcutsInhibit->hasInhibitor() == inhibit) {
        return true;
    }
    if (inhibit) {
        if (!m_keyboardShortcutsInhibit->inhibit(windowHandle())) {
            return false;
        }
    } else {
        m_keyboardShortcutsInhibit->uninhibit();
    }
    onKeyboardShortcutsInhibitStateChanged();
    return true;
}
