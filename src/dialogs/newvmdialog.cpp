/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dialogs/newvmdialog.h"

#include <array>

#include <QCheckBox>
#include <QCompleter>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QPointer>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include <KLocalizedString>
#include <KMessageWidget>

#include "const.h"
#include "dialogs/cloudconfigdialog.h"
#include "dialogs/editvmdialog.h"
#include "dialogs/newdiskpassworddialog.h"
#include "dialogs/settingsdialog.h"
#include "utils/utils.h"
#include "widgets/inlinemessage.h"

using namespace Qt::StringLiterals;

namespace
{

// Index of the step closest to `value`, clamped to the slider's own range.
int nearestStepIndex(const QList<int> &steps, int value, int minIndex = 0)
{
    int best = minIndex;
    int bestDiff = std::numeric_limits<int>::max();

    for (int i = minIndex; i < steps.size(); ++i) {
        const int diff = std::abs(steps.at(i) - value);
        if (diff < bestDiff) {
            bestDiff = diff;
            best = i;
        }
    }

    return best;
}

// First index whose step is >= minValue, so the slider cannot offer a value
// the spin box would clamp away.
int firstStepIndexAtLeast(const QList<int> &steps, int minValue)
{
    for (int i = 0; i < steps.size(); ++i) {
        if (steps.at(i) >= minValue)
            return i;
    }
    return steps.size() - 1;
}

// The OS family of a fallback entry, see populateOsCombo().
constexpr int FallbackFamilyRole = Qt::UserRole + 1;

// Letters and digits only, in lower case: "MS-DOS 6.22" gives "msdos622".
QString matchKey(QStringView text)
{
    QString key;
    for (const QChar c : text) {
        if (c.isLetterOrNumber())
            key += c.toLower();
    }
    return key;
}

QLabel *sectionLabel(const QString &text)
{
    auto *label = new QLabel(text);
    QFont font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

} // namespace

NewVmDialog::NewVmDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(i18n("New Virtual Machine"));

    m_ramSteps = RamSpinBox::steps();
    m_diskSteps = {1, 2, 4, 5, 8, 10, 12, 15, 16, 20, 25, 30, 40, 50, 60, 80, 100, 128, 160, 200, 256, 320, 400, 500, 640, 800, 1000, 1500, 2000};

    m_cloudConfig = SettingsDialog::deploymentDefaults();

    buildUi();

    resize(520, sizeHint().height());
}

// --- Construction ---

void NewVmDialog::buildUi()
{
    auto *mainLayout = new QVBoxLayout(this);

    // --- Name and icon ---

    auto *topLayout = new QHBoxLayout();

    auto *nameLayout = new QFormLayout();
    nameLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    nameEdit = new QLineEdit();
    nameEdit->setPlaceholderText(i18n("e.g. ubuntu-dev"));
    nameEdit->setClearButtonEnabled(true);
    nameLayout->addRow(i18n("Name:"), nameEdit);

    errorMessage = new KMessageWidget(this);
    InlineMessage::setType(errorMessage, KMessageWidget::Error);
    errorMessage->setCloseButtonVisible(false);
    errorMessage->setWordWrap(true);
    errorMessage->setFocusPolicy(Qt::NoFocus);
    auto messagePolicy = errorMessage->sizePolicy();
    messagePolicy.setHorizontalPolicy(QSizePolicy::Ignored);
    errorMessage->setSizePolicy(messagePolicy);
    errorMessage->setMinimumWidth(0);
    errorMessage->hide();
    connect(errorMessage, &KMessageWidget::hideAnimationFinished, this, [this]() {
        if (!errorMessage->isHidden())
            return;

        layout()->invalidate();
        layout()->activate();
        update();
    });

    topLayout->addLayout(nameLayout, 1);
    topLayout->addSpacing(12);

    iconSelector = new VmIconSelector();
    iconSelector->setSelectorSize(64);
    topLayout->addWidget(iconSelector, 0, Qt::AlignTop);

    mainLayout->addWidget(errorMessage);
    mainLayout->addLayout(topLayout);

    // --- Operating system ---

    mainLayout->addSpacing(8);
    mainLayout->addWidget(sectionLabel(i18n("Operating System")));

    osCombo = new QComboBox();
    osCombo->setEditable(true);
    osCombo->setInsertPolicy(QComboBox::NoInsert);
    osCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    osCombo->completer()->setFilterMode(Qt::MatchContains);
    osCombo->completer()->setCaseSensitivity(Qt::CaseInsensitive);
    osCombo->completer()->setCompletionMode(QCompleter::PopupCompletion);
    mainLayout->addWidget(osCombo);

    noTemplatesMessage = new KMessageWidget();
    noTemplatesMessage->setMessageType(KMessageWidget::Information);
    noTemplatesMessage->setCloseButtonVisible(false);
    noTemplatesMessage->setWordWrap(true);
    noTemplatesMessage->setFocusPolicy(Qt::NoFocus);
    noTemplatesMessage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    noTemplatesMessage->setMinimumWidth(0);
    noTemplatesMessage->hide();
    mainLayout->addWidget(noTemplatesMessage);

    auto *sourceLayout = new QVBoxLayout();
    sourceLayout->setContentsMargins(0, 4, 0, 0);

    cloudRadio = new QRadioButton(i18n("Automated install (cloud image)"));
    cloudRadio->setToolTip(i18n("Downloads the official cloud image and configures it through cloud-init."));
    sourceLayout->addWidget(cloudRadio);

    // Everything below the cloud image option, indented to belong to it.
    cloudOptions = new QWidget();
    auto *cloudOptionsLayout = new QVBoxLayout(cloudOptions);
    cloudOptionsLayout->setContentsMargins(24, 2, 0, 4);
    cloudOptionsLayout->setSpacing(4);

    auto *cloudImageLayout = new QHBoxLayout();
    cloudImageLabel = new QLabel(i18n("Architecture:"));
    cloudImageCombo = new QComboBox();
    cloudImageLayout->addWidget(cloudImageLabel);
    cloudImageLayout->addWidget(cloudImageCombo, 1);
    cloudOptionsLayout->addLayout(cloudImageLayout);

    auto *deployLayout = new QHBoxLayout();
    deployInfoLabel = new QLabel();
    deployInfoLabel->setWordWrap(true);
    cloudInitButton = new QPushButton(QIcon::fromTheme(u"preferences-system"_s), i18n("Configure…"));
    cloudInitButton->setToolTip(i18n("User, password, SSH keys, locale and packages applied on first boot."));
    deployLayout->addWidget(deployInfoLabel, 1);
    deployLayout->addWidget(cloudInitButton, 0, Qt::AlignTop);
    cloudOptionsLayout->addLayout(deployLayout);

    deployWarningMessage = new KMessageWidget();
    InlineMessage::setType(deployWarningMessage, KMessageWidget::Warning);
    deployWarningMessage->setCloseButtonVisible(false);
    deployWarningMessage->setWordWrap(true);
    deployWarningMessage->setFocusPolicy(Qt::NoFocus);
    deployWarningMessage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    deployWarningMessage->setMinimumWidth(0);
    deployWarningMessage->hide();
    cloudOptionsLayout->addWidget(deployWarningMessage);

    sourceLayout->addWidget(cloudOptions);

    isoRadio = new QRadioButton(i18n("Install from ISO"));
    sourceLayout->addWidget(isoRadio);

    auto *isoLayout = new QHBoxLayout();
    isoLayout->addSpacing(24);
    isoRequester = new KUrlRequester();
    isoRequester->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    isoRequester->setNameFilter(i18n("ISO Images (*.iso)"));
    isoRequester->lineEdit()->setClearButtonEnabled(true);
    isoLayout->addWidget(isoRequester, 1);
    sourceLayout->addLayout(isoLayout);

    blankRadio = new QRadioButton(i18n("Empty disk (no installation media)"));
    blankRadio->setToolTip(i18n("Creates the disk image only. Attach media later from the main window."));
    sourceLayout->addWidget(blankRadio);

    mainLayout->addLayout(sourceLayout);

    // --- Resources ---

    mainLayout->addSpacing(8);
    mainLayout->addWidget(sectionLabel(i18n("Resources")));

    auto *resourceLayout = new QFormLayout();
    resourceLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    ramSlider = new QSlider(Qt::Horizontal);
    ramSlider->setRange(0, m_ramSteps.size() - 1);
    ramSpin = new RamSpinBox();
    auto *ramLayout = new QHBoxLayout();
    ramLayout->addWidget(ramSlider, 1);
    ramLayout->addWidget(ramSpin);
    resourceLayout->addRow(i18n("Memory:"), ramLayout);

    cpuSlider = new QSlider(Qt::Horizontal);
    cpuSlider->setRange(1, 64);
    cpuSpin = new QSpinBox();
    cpuSpin->setRange(1, 64);
    cpuSpin->setSuffix(i18n(" Cores"));
    auto *cpuLayout = new QHBoxLayout();
    cpuLayout->addWidget(cpuSlider, 1);
    cpuLayout->addWidget(cpuSpin);
    resourceLayout->addRow(i18n("Processors:"), cpuLayout);

    diskSlider = new QSlider(Qt::Horizontal);
    diskSlider->setRange(0, m_diskSteps.size() - 1);
    diskSpin = new SteppedSpinBox();
    diskSpin->setSteps(m_diskSteps);
    diskSpin->setRange(m_diskSteps.first(), m_diskSteps.last());
    diskSpin->setSuffix(i18n(" GB"));
    auto *diskLayout = new QHBoxLayout();
    diskLayout->addWidget(diskSlider, 1);
    diskLayout->addWidget(diskSpin);
    resourceLayout->addRow(i18n("Disk:"), diskLayout);

    mainLayout->addLayout(resourceLayout);

    // --- Security ---

    mainLayout->addSpacing(8);
    mainLayout->addWidget(sectionLabel(i18n("Security")));

    auto *encryptLayout = new QHBoxLayout();
    encryptCheck = new QCheckBox(i18n("Encrypt system disk"));
    encryptCheck->setToolTip(i18n("Stores the system disk LUKS encrypted. Additional disks can be encrypted inside the guest."));
    passwordButton = new QToolButton();
    passwordButton->setIcon(QIcon::fromTheme(u"lock"_s));
    passwordButton->setToolTip(i18n("Set the password…"));
    passwordButton->setEnabled(false);
    passwordStatusLabel = new QLabel();
    passwordStatusLabel->setEnabled(false);
    encryptLayout->addWidget(encryptCheck);
    encryptLayout->addWidget(passwordButton);
    encryptLayout->addWidget(passwordStatusLabel, 1);
    mainLayout->addLayout(encryptLayout);

    // --- Buttons ---

    buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttonBox->button(QDialogButtonBox::Ok)->setText(i18n("Create"));
    buttonBox->button(QDialogButtonBox::Ok)->setIcon(QIcon::fromTheme(u"list-add"_s));

    customiseButton = buttonBox->addButton(i18n("Customize…"), QDialogButtonBox::ActionRole);
    customiseButton->setIcon(QIcon::fromTheme(u"configure"_s));
    customiseButton->setToolTip(i18n("Review and change the full hardware configuration before the machine is created."));

    mainLayout->addWidget(buttonBox);

    // --- Connections ---

    connect(nameEdit, &QLineEdit::textChanged, this, &NewVmDialog::onNameEdited);
    connect(nameEdit, &QLineEdit::textEdited, this, &NewVmDialog::activateValidationFeedback);
    connect(nameEdit, &QLineEdit::editingFinished, this, &NewVmDialog::activateValidationFeedback);
    connect(osCombo, &QComboBox::currentIndexChanged, this, &NewVmDialog::onOsChanged);
    connect(osCombo, &QComboBox::activated, this, &NewVmDialog::activateValidationFeedback);
    connect(osCombo->lineEdit(), &QLineEdit::editingFinished, this, &NewVmDialog::activateValidationFeedback);
    connect(cloudImageCombo, &QComboBox::activated, this, &NewVmDialog::activateValidationFeedback);
    connect(cloudImageCombo, &QComboBox::currentIndexChanged, this, &NewVmDialog::validateForm);

    connect(cloudRadio, &QRadioButton::toggled, this, &NewVmDialog::onSourceChanged);
    connect(isoRadio, &QRadioButton::toggled, this, &NewVmDialog::onSourceChanged);
    connect(blankRadio, &QRadioButton::toggled, this, &NewVmDialog::onSourceChanged);
    for (auto *radio : {cloudRadio, isoRadio, blankRadio})
        connect(radio, &QRadioButton::clicked, this, &NewVmDialog::activateValidationFeedback);
    connect(isoRequester, &KUrlRequester::textChanged, this, &NewVmDialog::validateForm);
    connect(isoRequester->lineEdit(), &QLineEdit::editingFinished, this, &NewVmDialog::activateValidationFeedback);

    connect(ramSlider, &QSlider::valueChanged, this, [this](int index) {
        if (index < 0 || index >= m_ramSteps.size())
            return;
        const QSignalBlocker blocker(ramSpin);
        ramSpin->setValue(m_ramSteps.at(index));
    });
    connect(ramSpin, &RamSpinBox::valueChanged, this, [this](int mb) {
        syncSlider(ramSlider, m_ramSteps, mb);
    });
    connect(ramSpin, &QAbstractSpinBox::editingFinished, ramSpin, &SteppedSpinBox::snapToStep);

    connect(cpuSlider, &QSlider::valueChanged, this, [this](int cores) {
        const QSignalBlocker blocker(cpuSpin);
        cpuSpin->setValue(cores);
    });
    connect(cpuSpin, &QSpinBox::valueChanged, this, [this](int cores) {
        const QSignalBlocker blocker(cpuSlider);
        cpuSlider->setValue(cores);
    });

    connect(diskSlider, &QSlider::valueChanged, this, [this](int index) {
        if (index < 0 || index >= m_diskSteps.size())
            return;
        const QSignalBlocker blocker(diskSpin);
        diskSpin->setValue(m_diskSteps.at(index));
    });
    connect(diskSpin, &QSpinBox::valueChanged, this, [this](int gb) {
        syncSlider(diskSlider, m_diskSteps, gb);
    });
    connect(diskSpin, &QAbstractSpinBox::editingFinished, diskSpin, &SteppedSpinBox::snapToStep);

    connect(cloudInitButton, &QPushButton::clicked, this, &NewVmDialog::openCloudConfigDialog);

    connect(encryptCheck, &QCheckBox::toggled, this, [this](bool on) {
        passwordButton->setEnabled(on);
        passwordStatusLabel->setText(on ? (m_diskPassword.isEmpty() ? i18n("No password set") : i18n("Password set")) : QString());
        activateValidationFeedback();
    });
    connect(passwordButton, &QToolButton::clicked, this, &NewVmDialog::openDiskPasswordDialog);

    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(customiseButton, &QPushButton::clicked, this, &NewVmDialog::openCustomiseDialog);

    cloudRadio->setChecked(true);
    updateDeployInfo();
    validateForm();
    nameEdit->setFocus(Qt::OtherFocusReason);
}

// --- Setters ---

void NewVmDialog::setExistingVmNames(const QStringList &names)
{
    m_existingVmNames = names;
    validateForm();
}

void NewVmDialog::setImageDatabase(ImageDatabase *db)
{
    m_imageDatabase = db;
    populateOsCombo();
}

void NewVmDialog::setNetworkManager(VirtualNetworkManager *mgr)
{
    m_networkManager = mgr;
}

void NewVmDialog::setMacUsageInfo(const QList<MacUsageInfo> &info)
{
    m_macUsageInfo = info;
}

void NewVmDialog::setVmUuids(const QMap<QString, QUuid> &vmUuids)
{
    m_vmUuids = vmUuids;
}

void NewVmDialog::setInstallerIso(const QString &path)
{
    // Name first: its OS detection may switch the source, the ISO comes after.
    if (nameEdit->text().trimmed().isEmpty())
        nameEdit->setText(QFileInfo(path).completeBaseName());

    isoRadio->setChecked(true);
    isoRequester->setText(path);
    onSourceChanged();
}

// --- Operating system list ---

void NewVmDialog::populateOsCombo()
{
    const QSignalBlocker blocker(osCombo);
    osCombo->clear();
    m_cloudImages.clear();

    auto *model = qobject_cast<QStandardItemModel *>(osCombo->model());

    constexpr std::array families{VMSpecs::OsFamily::Linux,
                                  VMSpecs::OsFamily::Windows,
                                  VMSpecs::OsFamily::BSD,
                                  VMSpecs::OsFamily::DOS,
                                  VMSpecs::OsFamily::Other};
    for (const auto family : families) {
        const QList<TemplateInfo> templates = m_imageDatabase ? m_imageDatabase->templatesForFamily(family) : QList<TemplateInfo>();
        if (templates.isEmpty())
            continue;

        osCombo->addItem(VMConfig::toUIString(family));
        if (model) {
            // Group header: visible, but not selectable.
            model->item(osCombo->count() - 1)->setEnabled(false);
        }

        for (const auto &tpl : templates) {
            for (const auto &release : tpl.releases) {
                const QString version = release.displayString();
                // No "Windows 98 98" for a name that already ends in the version.
                const bool named = version.isEmpty() || tpl.displayName.endsWith(u' ' + version) || tpl.displayName == version;
                const QString label = named ? tpl.displayName : u"%1 %2"_s.arg(tpl.displayName, version);
                osCombo->addItem(u"    "_s + label, QStringList{tpl.id, release.version});
            }
        }
    }

    // No template to offer: none installed or found, or all hidden. Creating a
    // VM must still work, with KEMU's general defaults; the family is chosen
    // all the same, as it decides more than the defaults (guest agents, the
    // clock, the icon).
    const bool withoutTemplates = osCombo->count() == 0;
    if (withoutTemplates) {
        for (const auto family : families) {
            osCombo->addItem(VMConfig::toUIString(family));
            osCombo->setItemData(osCombo->count() - 1, int(family), FallbackFamilyRole);
        }
        const bool someHidden = m_imageDatabase && !m_imageDatabase->allTemplates().isEmpty();
        noTemplatesMessage->setText(someHidden ? i18n("All operating system templates are hidden, so the new virtual machine gets general "
                                                      "settings. Show templates under Settings → Templates.")
                                               : i18n("No operating system templates were found, so the new virtual machine gets general "
                                                      "settings, and automated installation is unavailable. KEMU's installation may be "
                                                      "incomplete; templates can also be added under Settings → Templates."));
    }
    noTemplatesMessage->setVisible(withoutTemplates);

    // Select the first real entry, skipping the leading group header.
    for (int i = 0; i < osCombo->count(); ++i) {
        if (!osCombo->itemData(i).isNull() || !osCombo->itemData(i, FallbackFamilyRole).isNull()) {
            osCombo->setCurrentIndex(i);
            break;
        }
    }

    onOsChanged();
}

QString NewVmDialog::selectedTemplateId() const
{
    const QStringList data = osCombo->currentData().toStringList();
    return data.value(0);
}

QString NewVmDialog::selectedVersion() const
{
    const QStringList data = osCombo->currentData().toStringList();
    return data.value(1);
}

std::optional<VMSpecs::OsFamily> NewVmDialog::selectedFallbackFamily() const
{
    const QVariant family = osCombo->currentData(FallbackFamilyRole);
    if (family.isNull())
        return std::nullopt;
    return static_cast<VMSpecs::OsFamily>(family.toInt());
}

const TemplateInfo *NewVmDialog::selectedTemplate() const
{
    if (!m_imageDatabase)
        return nullptr;
    const QString id = selectedTemplateId();
    return id.isEmpty() ? nullptr : m_imageDatabase->findById(id);
}

bool NewVmDialog::hasCloudDeploy() const
{
    if (!m_imageDatabase)
        return false;

    const QString tplId = selectedTemplateId();
    const QString version = selectedVersion();
    if (tplId.isEmpty() || version.isEmpty())
        return false;

    // Both conditions matter: kdeneon ships installer ISOs only, and a release
    // can be marked as not quick-deployable even when images exist.
    return m_imageDatabase->isQuickDeployEnabled(tplId, version)
        && !m_imageDatabase->cloudImagesFor(tplId, version, SettingsDialog::showAllArchitectures()).isEmpty();
}

// --- Slots ---

void NewVmDialog::openCustomiseDialog()
{
    // Modal child: this dialog stays open behind it, exactly like the settings
    // dialog behind the "Change in Settings" link.
    EditVmDialog editor(EditVmDialog::Mode::PreCreate, this);
    editor.setExistingVmNames(m_existingVmNames);
    editor.setImageDatabase(m_imageDatabase);
    editor.setNetworkManager(m_networkManager);
    editor.setMacUsageInfo(m_macUsageInfo);
    editor.setVmUuids(m_vmUuids);

    // Show the UUID the VM will get, so it can be checked before creation.
    VMConfig preset = getResult();
    if (preset.uuid().isNull())
        preset.regenerateUuid(m_vmUuids.values());
    editor.setConfig(preset);
    // As the disk size field here: the template's minimum, not the project's.
    if (m_imageDatabase)
        editor.setMinimumSystemDiskGb(m_imageDatabase->minDiskGbFor(selectedTemplateId(), selectedVersion()));

    if (editor.exec() != QDialog::Accepted)
        return;

    m_customConfig = editor.getResult();
    m_hasCustomConfig = true;

    // Reflect what the editor changed in the fields this dialog owns --
    // otherwise getResult() would overwrite them from the widgets again.
    {
        const QSignalBlocker blockName(nameEdit);
        const QSignalBlocker blockRam(ramSpin);
        const QSignalBlocker blockCpu(cpuSpin);
        const QSignalBlocker blockDisk(diskSpin);

        cpuSpin->setMaximum(VMConfig::maxCoresForModel(m_customConfig.cpuModel()));
        cpuSlider->setMaximum(cpuSpin->maximum());

        nameEdit->setText(m_customConfig.name());
        ramSpin->setValue(m_customConfig.ramMb());
        cpuSpin->setValue(m_customConfig.cpuCoreCount());
        diskSpin->setValue(m_customConfig.diskSizeGb());

        if (isoRadio->isChecked() && !m_customConfig.isoPath().isEmpty())
            isoRequester->setText(m_customConfig.isoPath());
    }

    syncSlider(ramSlider, m_ramSteps, ramSpin->value());
    syncSlider(diskSlider, m_diskSteps, diskSpin->value());
    {
        const QSignalBlocker blocker(cpuSlider);
        cpuSlider->setValue(cpuSpin->value());
    }

    customiseButton->setText(i18n("Customized"));
    customiseButton->setToolTip(i18n("Hardware settings have been customized. Changing the operating system discards them."));

    iconSelector->loadFrom(m_customConfig, editor.iconManuallySet());

    updateIcon();
    updateDeployInfo();
    validateForm();
}

void NewVmDialog::onOsChanged()
{
    // A customisation belongs to the template it was made for.
    clearCustomisation();

    updateCloudImages();

    const bool cloudAvailable = hasCloudDeploy();
    cloudRadio->setEnabled(cloudAvailable);
    if (!cloudAvailable && cloudRadio->isChecked()) {
        // A detection-driven switch must not block the dialog: the ISO source
        // requires a file and is only ever selected deliberately.
        if (m_detectingOs)
            blankRadio->setChecked(true);
        else
            isoRadio->setChecked(true);
    }

    applyTemplateDefaults();
    updateIcon();
    onSourceChanged();
}

void NewVmDialog::onSourceChanged()
{
    const Source src = source();
    const bool isCloud = src == Source::CloudImage;

    cloudOptions->setVisible(isCloud);

    const bool showArchitectures = isCloud && cloudImageCombo->count() > 1;
    cloudImageLabel->setVisible(showArchitectures);
    cloudImageCombo->setVisible(showArchitectures);

    isoRequester->setEnabled(src == Source::InstallerIso);

    updateDeployInfo();
    validateForm();
}

void NewVmDialog::onNameEdited()
{
    detectOsFromName();
    updateDeployInfo();
    validateForm();
}

void NewVmDialog::openCloudConfigDialog()
{
    const CloudDeployConfig before = cloudConfig();

    CloudConfigDialog dialog(this);
    dialog.setConfig(before);

    if (dialog.exec() != QDialog::Accepted)
        return;

    m_cloudConfig = dialog.getResult();

    // Once the user has set a host name of their own, stop deriving it from
    // the VM name. Never the other way round.
    if (m_cloudConfig.hostname != before.hostname)
        m_hostnameIsDerived = false;

    updateDeployInfo();
}

void NewVmDialog::activateValidationFeedback()
{
    m_validationFeedbackActive = true;
    validateForm();
}

void NewVmDialog::validateForm()
{
    const QString name = nameEdit->text().trimmed();

    bool valid = true;
    QString visibleError;
    bool visibleErrorHasFocus = false;
    const auto reportError = [&](const QString &reason, QWidget *field) {
        valid = false;

        const QWidget *focusedWidget = QWidget::focusWidget();
        const bool fieldHasFocus = field && (field->hasFocus() || (focusedWidget && field->isAncestorOf(focusedWidget)));
        if (visibleError.isEmpty() || (fieldHasFocus && !visibleErrorHasFocus)) {
            visibleError = reason;
            visibleErrorHasFocus = fieldHasFocus;
        }
    };

    QString nameError;
    if (!VMConfig::isValidVmName(name, &nameError)) {
        reportError(nameError, nameEdit);
    } else if (m_existingVmNames.contains(name, Qt::CaseSensitive)) {
        reportError(i18n("A virtual machine named '%1' already exists.", name), nameEdit);
    }

    if (selectedTemplateId().isEmpty() && !selectedFallbackFamily())
        reportError(i18n("Please select an operating system."), osCombo);

    if (source() == Source::InstallerIso) {
        const QString iso = isoRequester->text().trimmed();
        QWidget *field = isoRadio->hasFocus() ? static_cast<QWidget *>(isoRadio) : static_cast<QWidget *>(isoRequester);
        if (iso.isEmpty()) {
            reportError(i18n("Please select an installation image."), field);
        } else if (!QFileInfo::exists(iso)) {
            reportError(i18n("The selected installation image does not exist."), field);
        }
    }

    if (source() == Source::CloudImage) {
        const CloudImageInfo img = selectedCloudImage();
        if (!img.arch.isEmpty() && !ImageDatabase::isArchCompatible(img.arch))
            reportError(i18n("Foreign architecture. Emulation support is not yet available."), cloudImageCombo);
    }

    if (encryptCheck->isChecked() && m_diskPassword.isEmpty()) {
        QWidget *field = encryptCheck->hasFocus() ? static_cast<QWidget *>(encryptCheck) : static_cast<QWidget *>(passwordButton);
        reportError(i18n("Set a password for the system disk."), field);
    }

    if (visibleError.isEmpty() || !m_validationFeedbackActive) {
        if (!errorMessage->isHidden())
            errorMessage->animatedHide();
    } else {
        if (errorMessage->text() != visibleError)
            errorMessage->setText(visibleError);
        if (errorMessage->isHidden() || errorMessage->isHideAnimationRunning())
            errorMessage->animatedShow();
    }

    buttonBox->button(QDialogButtonBox::Ok)->setEnabled(valid);
    customiseButton->setEnabled(valid);
}

QString NewVmDialog::diskPassword() const
{
    return encryptCheck->isChecked() ? m_diskPassword : QString();
}

bool NewVmDialog::storeDiskPasswordInWallet() const
{
    return encryptCheck->isChecked() && m_storeDiskPassword;
}

void NewVmDialog::openDiskPasswordDialog()
{
    const QPointer<NewDiskPasswordDialog> dialog = new NewDiskPasswordDialog(this);
    dialog->setStoreInWallet(m_storeDiskPassword);
    const bool accepted = dialog->exec() == QDialog::Accepted;
    if (!dialog)
        return;
    if (accepted) {
        m_diskPassword = dialog->password();
        m_storeDiskPassword = dialog->storeInWallet();
        passwordStatusLabel->setText(i18n("Password set"));
        passwordButton->setToolTip(i18n("Change the password…"));
    }
    delete dialog;
    validateForm();
}

// --- Helpers ---

void NewVmDialog::updateCloudImages()
{
    m_cloudImages.clear();
    cloudImageCombo->clear();

    if (!m_imageDatabase)
        return;

    m_cloudImages = m_imageDatabase->cloudImagesFor(selectedTemplateId(), selectedVersion(), SettingsDialog::showAllArchitectures());

    for (int i = 0; i < m_cloudImages.size(); ++i)
        cloudImageCombo->addItem(m_cloudImages.at(i).arch, i);
}

void NewVmDialog::detectOsFromName()
{
    if (!m_imageDatabase)
        return;

    const QString name = nameEdit->text();
    if (name.isEmpty())
        return;

    // The longest matching keyword wins, and a release whose version is also
    // in the name beats one without ("debian12" picks Debian 12 directly).
    int bestIndex = -1;
    int bestScore = -1;
    for (int i = 0; i < osCombo->count(); ++i) {
        const QStringList data = osCombo->itemData(i).toStringList();
        const QString id = data.value(0);
        if (id.isEmpty())
            continue;

        int keywordLength = 0;
        if (name.contains(id, Qt::CaseInsensitive)) {
            keywordLength = id.size();
        } else if (const TemplateInfo *tpl = m_imageDatabase->findById(id)) {
            // The id need not be what users type ("win11" vs. "windows").
            if (!tpl->displayName.isEmpty() && name.contains(tpl->displayName, Qt::CaseInsensitive))
                keywordLength = tpl->displayName.size();
        }
        if (keywordLength == 0)
            continue;

        int score = keywordLength;
        const QString version = data.value(1);
        if (!version.isEmpty() && name.contains(version, Qt::CaseInsensitive))
            score += 1000;

        if (score > bestScore) {
            bestScore = score;
            bestIndex = i;
        }
    }

    if (bestIndex < 0)
        bestIndex = osIndexForPartialName(name);

    if (bestIndex >= 0 && bestIndex != osCombo->currentIndex()) {
        m_detectingOs = true;
        osCombo->setCurrentIndex(bestIndex);
        m_detectingOs = false;
    }
}

int NewVmDialog::osIndexForPartialName(const QString &name) const
{
    // A name that begins like the entries of one template only: "MS-DOS",
    // "Kub" or "Windows 9". The longest shared beginning wins; a tie between
    // templates picks none. The first word must match whole, so that
    // "Archiv" does not pick Arch Linux.
    const QString key = matchKey(name);
    const qsizetype firstWord = matchKey(name.section(u' ', 0, 0, QString::SectionSkipEmpty)).size();
    const qsizetype minLength = qMax<qsizetype>(firstWord, 3);

    int bestIndex = -1;
    QString bestId;
    qsizetype bestLength = 0;
    bool ambiguous = false;
    for (int i = 0; i < osCombo->count(); ++i) {
        // Group headers and fallback families have no template id.
        const QString id = osCombo->itemData(i).toStringList().value(0);
        if (id.isEmpty())
            continue;
        const QString label = matchKey(osCombo->itemText(i));
        qsizetype length = 0;
        while (length < key.size() && length < label.size() && key.at(length) == label.at(length))
            ++length;
        if (length < minLength)
            continue;
        if (length > bestLength) {
            bestLength = length;
            bestIndex = i;
            bestId = id;
            ambiguous = false;
        } else if (length == bestLength && id != bestId) {
            ambiguous = true;
        }
    }
    return ambiguous ? -1 : bestIndex;
}

void NewVmDialog::applyTemplateDefaults()
{
    const QString tplId = selectedTemplateId();
    if (tplId.isEmpty() && !selectedFallbackFamily())
        return;

    // A fallback entry has the general defaults: those of templates.json if
    // it was found, otherwise KEMU's own.
    VMConfig defaults;
    if (m_imageDatabase)
        defaults = tplId.isEmpty() ? m_imageDatabase->globalDefaults() : m_imageDatabase->defaultsFor(tplId);

    cpuSpin->setMaximum(VMConfig::maxCoresForModel(defaults.cpuModel()));
    cpuSlider->setMaximum(cpuSpin->maximum());
    cpuSpin->setValue(defaults.cpuCoreCount());

    ramSpin->setValue(defaults.ramMb());

    // minDiskGbFor() already falls back to the project default, so no qMax():
    // it would override a template that deliberately asks for less.
    const int minDisk = m_imageDatabase ? m_imageDatabase->minDiskGbFor(tplId, selectedVersion()) : KEMUConst::DefaultMinDiskSizeGB;

    diskSpin->setMinimum(minDisk);
    diskSlider->setMinimum(firstStepIndexAtLeast(m_diskSteps, minDisk));
    diskSpin->setValue(qMax(defaults.diskSizeGb(), minDisk));
}

void NewVmDialog::updateIcon()
{
    if (const TemplateInfo *tpl = selectedTemplate())
        iconSelector->followOs(tpl->osFamily, tpl->id, tpl->iconHint);
    else if (const auto family = selectedFallbackFamily())
        iconSelector->followOs(*family, QString());
}

void NewVmDialog::updateDeployInfo()
{
    const CloudDeployConfig config = cloudConfig();

    const bool hasSshKeys = !config.sshKeys.isEmpty();
    const bool hasPassword = !config.password.isEmpty();
    const bool hasLogin = hasSshKeys || hasPassword;

    QString info;
    if (hasLogin) {
        const QString credentials = hasSshKeys ? i18n("SSH key") : i18n("password");
        info = i18n("User \"%1\", host name \"%2\", %3.", config.username, config.hostname, credentials);
    } else {
        info = i18n("User \"%1\", host name \"%2\".", config.username, config.hostname);
    }
    if (!config.customTemplateId.isEmpty())
        info += u' ' + i18n("Cloud-init template \"%1\".", config.customTemplateId);
    deployInfoLabel->setText(u"<small>%1</small>"_s.arg(info.toHtmlEscaped()));

    if (hasLogin) {
        if (!deployWarningMessage->isHidden())
            deployWarningMessage->animatedHide();
    } else {
        const QString warning = i18n("No SSH key or password is configured. You will not be able to log in to the new virtual machine.");
        if (deployWarningMessage->text() != warning)
            deployWarningMessage->setText(warning);
        if (deployWarningMessage->isHidden() || deployWarningMessage->isHideAnimationRunning())
            deployWarningMessage->animatedShow();
    }
}

void NewVmDialog::clearCustomisation()
{
    if (!m_hasCustomConfig)
        return;

    m_hasCustomConfig = false;
    m_customConfig = {};

    customiseButton->setText(i18n("Customize…"));
    customiseButton->setToolTip(i18n("Review and change the full hardware configuration before the machine is created."));
}

QStringList NewVmDialog::usedMacAddresses() const
{
    QStringList macs;
    for (const auto &info : m_macUsageInfo)
        macs << info.mac;
    return macs;
}

void NewVmDialog::syncSlider(QSlider *slider, const QList<int> &steps, int value)
{
    const QSignalBlocker blocker(slider);
    slider->setValue(nearestStepIndex(steps, value, slider->minimum()));
}

// --- Results ---

NewVmDialog::Source NewVmDialog::source() const
{
    if (cloudRadio->isChecked())
        return Source::CloudImage;
    if (isoRadio->isChecked())
        return Source::InstallerIso;
    return Source::BlankDisk;
}

QString NewVmDialog::installerIsoPath() const
{
    return source() == Source::InstallerIso ? isoRequester->text().trimmed() : QString();
}

CloudImageInfo NewVmDialog::selectedCloudImage() const
{
    if (source() != Source::CloudImage || m_cloudImages.isEmpty())
        return {};

    const int index = cloudImageCombo->currentIndex() >= 0 ? cloudImageCombo->currentData().toInt() : 0;
    return m_cloudImages.value(index);
}

CloudDeployConfig NewVmDialog::cloudConfig() const
{
    CloudDeployConfig config = m_cloudConfig;

    if (m_hostnameIsDerived)
        config.hostname = Utils::vmNameToHostname(nameEdit->text().trimmed());

    // Template ids always follow the current selection.
    if (const TemplateInfo *tpl = selectedTemplate()) {
        config.templateId = tpl->cloudInitTemplate;
        config.networkTemplateId = tpl->networkTemplate;
    }

    return config;
}

VMConfig NewVmDialog::getResult() const
{
    const TemplateInfo *tpl = selectedTemplate();

    VMConfig config;
    if (m_hasCustomConfig)
        config = m_customConfig;
    else if (m_imageDatabase)
        config = tpl ? m_imageDatabase->defaultsFor(tpl->id) : m_imageDatabase->globalDefaults();

    config.setName(nameEdit->text().trimmed());
    config.setDistroId(selectedTemplateId());
    if (tpl)
        config.setOsFamily(tpl->osFamily);
    else if (const auto family = selectedFallbackFamily())
        config.setOsFamily(*family);

    config.setRamMb(ramSpin->value());
    config.setCpuCoreCount(cpuSpin->value());
    config.setDiskSizeGb(diskSpin->value());

    if (!m_hasCustomConfig) {
        // Architecture follows the image for cloud deployments; otherwise the
        // CPU model decides, with the host architecture as the fallback.
        const QString imageArch = source() == Source::CloudImage ? selectedCloudImage().arch : QString();
        if (!imageArch.isEmpty()) {
            config.setArchitecture(VMConfig::parseArchitecture(imageArch));
        } else {
            QString hint = VMConfig::x86ArchHint(config.cpuModel());
            if (hint.isEmpty())
                hint = ImageDatabase::hostArch();
            config.setArchitecture(VMConfig::parseArchitecture(hint));
        }

        // A template may ask for an adapter this QEMU lacks.
        if (!VMConfig::isGpuTypeAvailable(config.gpuType()))
            config.setGpuType(VMConfig::fallbackGpuType());
        if (!VMConfig::isGpu3dAvailable())
            config.setGpu3dAcceleration(false);
    }

    // The installer medium lives in this dialog's own field, so it must be
    // applied even when a customised configuration is in play.
    if (source() == Source::InstallerIso) {
        config.setISOPath(installerIsoPath());
        config.setBootFromIso(true);
    }

    iconSelector->applyTo(config);

    config.ensureMacAddress(usedMacAddresses());

    return config;
}
