/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <KColorScheme>
#include <KConfig>
#include <KConfigGroup>
#include <KLocalizedString>
#include <KMessageBox>
#include <KPageDialog>
#include <KPageWidgetItem>
#include <KSharedConfig>
#include <KUser>

#include "utils/cloudimagedeployer.h"
#include "utils/externaltools.h"
#include "utils/virtualnetworkmanager.h"

using namespace Qt::StringLiterals;

class ImageDatabase;
class KMessageWidget;
class StatusList;
class TemplatesSettingsPage;

class SettingsDialog : public KPageDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(QWidget *parent = nullptr);

    enum Page {
        Appearance,
        General,
        Display,
        AutomatedDeploy,
        VirtualNetworks,
        Templates,
        // Tabs of the System page
        Firmware,
        Executables,
        QemuSandbox,
        Capabilities
    };
    void setPage(Page page);
    // Shows the Templates page and imports the package there once shown.
    void importTemplatePackage(const QString &path);

    static QString getVmBasePath();
    static QString defaultVmBasePath();
    // The directory entered, also while unused. VMs boot with Utils::configuredOvmfDir().
    static QString getOvmfPath();
    static bool isPerformanceMonitorEnabled();
    static QSize getDefaultResolution();
    static bool showAllArchitectures();
    static bool cloneRegenerateMac();

    // Off by default. Start minimized only applies while the tray icon is on.
    static bool systemTrayIconEnabled();
    static bool startMinimizedToTray();
    static bool importRegenerateMac();

    // Whether QEMU is started with its seccomp filter (-sandbox). Off by
    // default: the filter denies spawn, privilege changes and resource
    // control, which kills QEMU with SIGSYS when a feature needs them.
    static bool qemuSeccompSandbox();

    static bool inhibitScreensaverAlways();
    static bool inhibitScreensaverFullscreen();
    static bool inhibitScreensaverPointerGrab();

    // Guest defaults for a new deployment. hostname, templateId and
    // networkTemplateId are left empty; the caller fills them in.
    [[nodiscard]] static CloudDeployConfig deploymentDefaults();

    void setNetworkManager(VirtualNetworkManager *mgr);
    void setImageDatabase(ImageDatabase *db);

    // Saves first; stays open if the settings cannot be saved.
    void accept() override;

private Q_SLOTS:
    void browseVmDir();
    void browseOvmfDir();

    [[nodiscard]] bool saveSettings();

    void addNetwork();
    void editNetwork();
    void removeNetwork();
    void onNetworkSelectionChanged();

private:
    void setupAppearancePage();
    void setupGeneralPage();
    void setupSystemPage();
    QWidget *createFirmwareTab();
    void updateFirmwareStatus();
    // Empty while searching automatically.
    QString selectedFirmwareDir() const;
    QWidget *createExecutablesTab();
    QWidget *createSandboxTab();
    QWidget *createCapabilitiesTab();
    void refreshCapabilities();
    void listCapabilities();
    void setupDisplayPage();
    void setupAutomatedDeployPage();

    void setupVirtualNetworksPage();
    void setupTemplatesPage();
    void refreshNetworkTable();

    QMap<Page, KPageWidgetItem *> m_pages;
    QTabWidget *m_systemTabs = nullptr;
    KMessageWidget *m_capabilityWarning = nullptr;
    StatusList *m_capabilityList = nullptr;
    TemplatesSettingsPage *m_templatesPage = nullptr;

    QLineEdit *pathEdit = nullptr;
    QCheckBox *ovmfAutoCheck = nullptr;
    QLineEdit *ovmfEdit = nullptr;
    StatusList *m_firmwareList = nullptr;

    struct ToolWidgets {
        ExternalTools::Tool tool;
        QLineEdit *pathEdit = nullptr;
        QLabel *statusLabel = nullptr;
    };
    QList<ToolWidgets> m_toolWidgets;
    void updateToolVersion(int index);

    QLineEdit *deployUserEdit = nullptr;
    QPlainTextEdit *deploySshKeysEdit = nullptr;
    QCheckBox *deployPasswordLoginCheck = nullptr;
    QComboBox *deployTimezoneCombo = nullptr;
    QComboBox *deployLocaleCombo = nullptr;
    QComboBox *deployKbCombo = nullptr;
    QCheckBox *deployInstallDesktopCheck = nullptr;

    static QStringList detectHostSshKeys();

    QCheckBox *trayIconCheck = nullptr;
    QCheckBox *startMinimizedCheck = nullptr;

    QCheckBox *perfMonitorCheck = nullptr;
    QComboBox *resolutionCombo = nullptr;

    QCheckBox *ssAlwaysCheck = nullptr;
    QCheckBox *ssFullscreenCheck = nullptr;
    QCheckBox *ssGrabCheck = nullptr;

    QCheckBox *allArchCheck = nullptr;
    QCheckBox *cloneRegenerateMacCheck = nullptr;
    QCheckBox *importRegenerateMacCheck = nullptr;
    QCheckBox *seccompSandboxCheck = nullptr;

    VirtualNetworkManager *m_networkManager = nullptr;
    QTableWidget *networkTable = nullptr;
    QPushButton *netAddButton = nullptr;
    QPushButton *netEditButton = nullptr;
    QPushButton *netRemoveButton = nullptr;
};
