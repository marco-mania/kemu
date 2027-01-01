/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMetaEnum>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <KColorScheme>
#include <KLineEdit>
#include <KLocalizedString>
#include <KUrlRequester>

#include "dialogs/diskdialog.h"
#include "utils/imagedatabase.h"
#include "utils/virtualnetworkmanager.h"
#include "utils/vmconfig.h"
#include "widgets/ramspinbox.h"
#include "widgets/vmiconselector.h"

using namespace Qt::StringLiterals;

class KMessageWidget;
class PowerOfTwoSpinBox;

class EditVmDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Mode {
        PreCreate, // VM does not exist yet: everything is still negotiable
        Edit // VM exists on disk: some choices are already baked in
    };

    explicit EditVmDialog(Mode mode, QWidget *parent = nullptr);

    VMConfig getResult() const;

    void setConfig(const VMConfig &config);
    // The smallest size for a new system disk, such as the template asks for.
    void setMinimumSystemDiskGb(int sizeGb);

    // Show the configuration without allowing changes. Call after setConfig().
    // frozen: linked clones depend on the VM rather than it running.
    void setReadOnly(bool readOnly, bool frozen = false);
    // Where a card in the details view of the main window leads.
    enum class Setting {
        General, // the first page
        Cores,
        Memory,
        Chipset,
        Firmware,
        Disk,
        Display,
        Sound,
        Usb,
        Network,
        PortForwarding,
        SharedFolder
    };
    // Opens on the tab of @p setting, with the focus in its field. For a disk,
    // @p diskIndex is its row: 0 for the system disk, then the further disks.
    void showSetting(Setting setting, int diskIndex = 0);
    [[nodiscard]] bool isReadOnly() const
    {
        return m_readOnly;
    }

    void setExistingVmNames(const QStringList &names);
    void setMacUsageInfo(const QList<MacUsageInfo> &info);
    void setVmUuids(const QMap<QString, QUuid> &vmUuids);

    void setImageDatabase(ImageDatabase *db);
    void setNetworkManager(VirtualNetworkManager *mgr);

    [[nodiscard]] bool iconManuallySet() const;

    struct NewDisk {
        DiskConfig disk;
        int sizeGb = 0;
        QString sourcePath; // empty: blank image
    };
    struct RemovedDisk {
        QString fileName;
        QString keepPath; // empty: delete the image
    };

    // Edit mode only; call before setConfig().
    void setVmDirectory(const QString &path, bool seedIsoPresent);
    [[nodiscard]] QList<NewDisk> newDisks() const;
    [[nodiscard]] QList<RemovedDisk> removedDisks() const;

    // Rereads whether the wallet holds the disk password.
    void refreshEncryptionState();
    // After the system disk was en- or decrypted while the dialog is open.
    void setDiskKeyId(const QString &keyId);
    // After expandDiskRequested() succeeded.
    void diskExpanded(const QString &diskPath, int sizeGb);

Q_SIGNALS:
    // The disks change at once, independent of OK/Cancel. @p parent asks
    // and shows the progress.
    void encryptSystemDiskRequested(QWidget *parent);
    void decryptSystemDiskRequested(QWidget *parent);
    void changeDiskPasswordRequested(QWidget *parent);
    void storeDiskPasswordRequested(QWidget *parent);
    void forgetDiskPasswordRequested(QWidget *parent);
    // An existing disk; @p parent shows the progress.
    void compactDiskRequested(const QString &diskPath, QWidget *parent);
    // Grow @p diskPath to @p sizeGb; diskExpanded() tells the dialog.
    void expandDiskRequested(const QString &diskPath, int sizeGb, QWidget *parent);

private Q_SLOTS:
    void browseSharedDir();
    void onMachineTypeChanged(int index);
    void onRamSpinChanged(int mb);
    void onOsFamilyChanged(int index);
    void onOsNameChanged(int index);
    void onGpuDisplayChanged();

    void onNameChanged(const QString &text);

    void addPortForwardRow();
    void removePortForwardRow();

private:
    // The adapter's VRAM in gpuMemSpin, or "Automatic" when the host GPU
    // provides it (3D).
    void showVideoMemory(VMSpecs::GpuType gpu, bool automatic);
    void applyEncryptionConstraints();
    [[nodiscard]] DiskDialog::Encryption encryptionState() const;
    // Its icon tells whether it is encrypted.
    void updateSystemDiskItem();
    [[nodiscard]] QString systemDiskPath() const;
    // Marks settings whose helper program is missing.
    void updateToolWarnings();
    void filterOsVariants(VMSpecs::OsFamily osFamily); // e.g. Distributions for Linux
    void updateIconForOs();
    void updateDeviceAvailability();
    void updateInputDeviceAvailability();
    void updateNetworkCardDependencies();

    void validateForm();

    void addDisk();
    void editSelectedDisk();
    void editSystemDisk();
    void removeSelectedDisk();
    // Falls back to IDE without a PCI bus.
    void setSystemDiskInterface(VMSpecs::DiskInterface diskInterface);
    // Index into m_disks, or one of these.
    static constexpr int SystemDiskSelected = -1;
    static constexpr int NoDiskSelected = -2;
    [[nodiscard]] int selectedDiskIndex() const;
    // The OS family the combo holds, as int; -1 while none is chosen.
    [[nodiscard]] int osFamilyValue() const;
    void refreshDiskList();
    void updateDiskButtons();
    [[nodiscard]] QString nextFreeDiskFileName() const;
    [[nodiscard]] QString storageLayoutError() const;

    QStringList existingVmNames;

    VmIconSelector *iconSelector = nullptr;

    QLineEdit *nameEdit = nullptr;
    QPlainTextEdit *commentEdit = nullptr;
    QComboBox *osFamilyCombo = nullptr;
    QComboBox *osNameCombo = nullptr;
    QLabel *osNameLabel = nullptr;

    QComboBox *cpuCombo = nullptr;
    QCheckBox *kvmCheck = nullptr;
    QSlider *ramSlider = nullptr;
    RamSpinBox *ramSpin = nullptr;
    QCheckBox *balloonCheck = nullptr;
    QCheckBox *preallocCheck = nullptr;
    QSpinBox *cpuSpin = nullptr;
    KUrlRequester *isoPathRequester = nullptr;
    QLabel *isoPathLabel = nullptr;
    QCheckBox *bootFromIsoCheck = nullptr;
    KUrlRequester *floppyPathRequester = nullptr;
    QLabel *floppyPathLabel = nullptr;
    QCheckBox *bootFromFloppyCheck = nullptr;
    QLineEdit *extraArgsEdit = nullptr;
    QCheckBox *guestAgentCheck = nullptr;

    QComboBox *gpuCombo = nullptr;
    QSpinBox *monitorCountSpin = nullptr;
    QLabel *monitorCountLabel = nullptr;
    KMessageWidget *monitorMessage = nullptr;
    PowerOfTwoSpinBox *gpuMemSpin = nullptr;
    QToolButton *gpuMemPresetButton = nullptr;
    // What gpuMemSpin holds while it shows "Automatic".
    int m_vramMb = GlobalDefaults.gpuMemMb;
    bool m_updatingMemory = false;
    // Checkable: its title switches 3D on and off.
    QGroupBox *accel3dGroup = nullptr;
    // The guest's OpenGL driver: virgl, or that of the host GPU.
    QRadioButton *universalRadio = nullptr;
    QRadioButton *nativeContextRadio = nullptr;
    QCheckBox *vulkanCheck = nullptr;
    QLabel *vulkanDescription = nullptr;
    // Shows and hides advanced3dPanel: host blobs and their memory window.
    QToolButton *advanced3dButton = nullptr;
    QWidget *advanced3dPanel = nullptr;
    QCheckBox *hostBlobsCheck = nullptr;
    QLabel *hostBlobsDescription = nullptr;
    // Whether 3D is wanted; it returns once the adapter allows it again.
    bool m_accel3dChoice = GlobalDefaults.gpu3dAcceleration;
    // What hostBlobsCheck shows while neither Vulkan nor the native context
    // needs it.
    bool m_hostBlobsChoice = GlobalDefaults.gpuHostBlobs;
    QLabel *hostmemLabel = nullptr;
    PowerOfTwoSpinBox *hostmemSpin = nullptr; // the memory window of host blobs
    QToolButton *hostmemPresetButton = nullptr;
    KMessageWidget *gpuMessage = nullptr;
    QComboBox *audioCombo = nullptr;
    QPushButton *sb16ConfigButton = nullptr;
    VMSpecs::DiskInterface m_systemDiskInterface = GlobalDefaults.diskInterface;
    QTreeWidget *diskTree = nullptr;
    QPushButton *addDiskButton = nullptr;
    QPushButton *editDiskButton = nullptr;
    QPushButton *removeDiskButton = nullptr;
    KMessageWidget *storageWarningMessage = nullptr;
    QLabel *usbControllerLabel = nullptr;
    QComboBox *usbCombo = nullptr;
    QComboBox *mouseCombo = nullptr;
    QComboBox *keyboardCombo = nullptr;
    QComboBox *machineCombo = nullptr;
    QCheckBox *uefiCheck = nullptr;
    QCheckBox *localTimeCheck = nullptr;
    QCheckBox *tpmCheck = nullptr;
    KMessageWidget *tpmToolWarning = nullptr;
    KMessageWidget *shareToolWarning = nullptr;
    QCheckBox *secureBootCheck = nullptr;
    QCheckBox *acpiCheck = nullptr;
    QComboBox *exitActionCombo = nullptr;

    int m_systemDiskGb = 0; // current size, rounded up; 0 if unknown
    int m_newSystemDiskGb = GlobalDefaults.diskSizeGb; // to create; the configured size otherwise
    int m_minSystemDiskGb = KEMUConst::DefaultMinDiskSizeGB; // for m_newSystemDiskGb
    QPointer<DiskDialog> m_openDiskDialog; // properties of m_openDiskPath
    QString m_openDiskPath;
    QComboBox *guestShutdownActionCombo = nullptr;
    QLineEdit *sharedPathEdit = nullptr;
    QLineEdit *sharedNameEdit = nullptr;
    QComboBox *netCombo = nullptr;
    QLineEdit *macEdit = nullptr;
    QPushButton *regenerateMacButton = nullptr;
    QTableWidget *portForwardTable = nullptr;
    QPushButton *addPortFwdButton = nullptr;
    QPushButton *removePortFwdButton = nullptr;
    QComboBox *networkModeCombo = nullptr;
    QComboBox *virtualNetworkCombo = nullptr;
    QLineEdit *hostnameEdit = nullptr;
    QWidget *userModeGroup = nullptr;
    QWidget *vdeGroup = nullptr;

    KMessageWidget *nameWarningMessage = nullptr;
    KMessageWidget *macWarningMessage = nullptr;
    KMessageWidget *hostnameWarningMessage = nullptr;

    QLineEdit *uuidEdit = nullptr;
    QPushButton *regenerateUuidButton = nullptr;
    KMessageWidget *uuidWarningMessage = nullptr;
    QList<std::pair<QString SmbiosSystemInfo::*, QLineEdit *>> m_smbiosEdits;

    QDialogButtonBox *buttonBox = nullptr;

    ImageDatabase *m_imageDatabase = nullptr;
    VirtualNetworkManager *m_networkManager = nullptr;

    QList<MacUsageInfo> m_macUsageInfo;
    QStringList usedMacAddresses() const;
    QMap<QString, QUuid> m_vmUuids;

    Mode m_mode = Mode::Edit;
    bool m_readOnly = false;
    QTabWidget *m_tabs = nullptr;
    VMConfig m_original;
    QString m_lastAutoHostname;

    void applyModeConstraints();

    void resetToFactoryDefaults();

    Sb16Config m_sb16Config;

    struct DiskEntry {
        DiskConfig disk;
        bool exists = true;
        int sizeGb = 0;
        QString sourcePath;
    };
    QList<DiskEntry> m_disks;
    QList<RemovedDisk> m_removedDisks;
    QString m_vmDir;
    bool m_seedIsoPresent = false;
};
