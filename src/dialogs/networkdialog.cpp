/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "networkdialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>

#include <KColorScheme>
#include <KLocalizedString>
#include <KMessageWidget>

#include <algorithm>

#include "utils/utils.h"
#include "widgets/contextualhelp.h"
#include "widgets/fixedwidthformlayout.h"
#include "widgets/inlinemessage.h"

using namespace Qt::StringLiterals;

namespace
{
QLabel *createHintLabel()
{
    auto *label = new QLabel;
    Utils::setTextColor(label, KColorScheme(QPalette::Active, KColorScheme::Window).foreground(KColorScheme::InactiveText).color());
    return label;
}

QString textOf(const QLineEdit *edit)
{
    return edit->text().trimmed();
}

std::optional<quint32> ipv4(const QString &text)
{
    const QHostAddress address(text);
    if (address.protocol() != QAbstractSocket::IPv4Protocol)
        return std::nullopt;
    return address.toIPv4Address();
}
}

NetworkDialog::NetworkDialog(Mode mode, const VirtualNetwork &network, const QList<VirtualNetwork> &existing, QWidget *parent)
    : QDialog(parent)
    , m_mode(mode)
    , m_network(network)
    , m_others(existing)
{
    if (mode == Mode::Edit)
        m_others.removeAll(network);

    setWindowTitle(mode == Mode::Add ? i18n("New Virtual Network") : i18n("Edit Virtual Network"));

    auto *form = new FixedWidthFormLayout(this);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setSizeConstraint(QLayout::SetFixedSize);

    m_message = InlineMessage::create(KMessageWidget::Error, this);
    form->addRow(m_message);
    addAddressRows(form);
    addDhcpRows(form);
    addDnsRows(form);
    addNatRows(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connectFields();
    refresh();
    form->activate();
    form->lockWidth();

    // Nobody is about to correct what was stored: it does not wait.
    if (mode == Mode::Edit) {
        const QList<Problem> stored = problems();
        for (const Problem &problem : stored)
            leave({problem.field});
        if (!stored.isEmpty())
            stored.first().editor->setFocus();
    }
}

NetworkDialog::~NetworkDialog()
{
    // The fields report losing the focus; later, the members are gone.
    hide();
}

void NetworkDialog::addAddressRows(QFormLayout *form)
{
    m_nameEdit = new QLineEdit(m_network.name);
    m_nameEdit->setPlaceholderText(u"lab-net"_s);
    m_nameEdit->setReadOnly(m_mode == Mode::Edit);
    form->addRow(i18n("Name:"), m_nameEdit);

    m_gatewayEdit = new QLineEdit(m_network.gateway);
    m_gatewayEdit->setPlaceholderText(u"192.168.100.1"_s);
    m_gatewayEdit->setToolTip(i18n("Gateway address of the virtual network."));
    form->addRow(i18n("Gateway:"), m_gatewayEdit);

    m_prefixSpin = new QSpinBox;
    m_prefixSpin->setRange(8, 30);
    m_prefixSpin->setValue(m_network.prefixLength);
    m_prefixSpin->setSuffix(u" (CIDR)"_s);
    form->addRow(i18n("Prefix length:"), m_prefixSpin);

    m_subnetLabel = createHintLabel();
    form->addRow(u""_s, m_subnetLabel);
}

void NetworkDialog::addDhcpRows(QFormLayout *form)
{
    m_dhcpCheck = new QCheckBox(i18n("Enable DHCP"));
    m_dhcpCheck->setChecked(m_network.enableDhcp);
    form->addRow(m_dhcpCheck);

    const QString toolTip = i18n("Leave both DHCP range fields empty to use an automatic range.");
    m_dhcpStartEdit = new QLineEdit(m_network.dhcpRangeStart);
    m_dhcpStartEdit->setPlaceholderText(i18n("Automatic"));
    m_dhcpStartEdit->setToolTip(toolTip);
    m_dhcpStartLabel = new QLabel(i18n("DHCP range start:"));
    form->addRow(m_dhcpStartLabel, m_dhcpStartEdit);

    m_dhcpEndEdit = new QLineEdit(m_network.dhcpRangeEnd);
    m_dhcpEndEdit->setPlaceholderText(i18n("Automatic"));
    m_dhcpEndEdit->setToolTip(toolTip);
    m_dhcpEndLabel = new QLabel(i18n("DHCP range end:"));
    form->addRow(m_dhcpEndLabel, m_dhcpEndEdit);
}

void NetworkDialog::addDnsRows(QFormLayout *form)
{
    m_dnsCheck = new QCheckBox(i18n("Enable DNS server"));
    m_dnsCheck->setChecked(m_network.enableDns);
    form->addRow(ContextualHelp::beside(m_dnsCheck,
                                        i18n("Resolves the VMs' hostnames inside this network "
                                             "(\"<hostname>.<DNS domain>\"). Other queries are forwarded "
                                             "to the host resolver only if NAT is enabled. Requires DHCP.")));

    m_domainEdit = new QLineEdit(m_network.dnsDomain);
    m_domainEdit->setToolTip(
        i18n("Domain of the VMs' names and search domain handed to guests. "
             "Leave empty for \"<network>.internal\"."));
    m_domainLabel = new QLabel(i18n("DNS domain:"));
    form->addRow(m_domainLabel, m_domainEdit);

    m_domainHint = createHintLabel();
    m_domainHint->setWordWrap(true);
    form->addRow(u""_s, m_domainHint);
}

void NetworkDialog::addNatRows(QFormLayout *form)
{
    m_natCheck = new QCheckBox(i18n("Enable NAT (Internet access)"));
    m_natCheck->setChecked(m_network.enableNat);
    m_natCheck->setToolTip(
        i18n("When disabled, the virtual network is completely isolated "
             "from the host network (air-gapped)."));
    form->addRow(m_natCheck);

    m_hostAccessCheck = new QCheckBox(i18n("Allow access to host services"));
    m_hostAccessCheck->setChecked(m_network.allowHostAccess);
    m_hostAccessCheck->setToolTip(
        i18n("Guests can reach services listening on the host's loopback "
             "interface (127.0.0.1) via the gateway address."));
    form->addRow(m_hostAccessCheck);

    m_portForwardsCheck = new QCheckBox(i18n("Enable port forwarding"));
    m_portForwardsCheck->setChecked(!m_network.portForwards.isEmpty());
    form->addRow(m_portForwardsCheck);

    m_portForwardsEdit = new QLineEdit(m_network.portForwards.join(u", "_s));
    m_portForwardsEdit->setPlaceholderText(u"tcp/8080:192.168.100.50:80, tcp/2222:192.168.100.51:22"_s);
    m_portForwardsEdit->setToolTip(
        i18n("Comma-separated list of port forwards from host to guest.\n"
             "Format: protocol/hostPort:guestIp:guestPort"));
    m_portForwardsLabel = new QLabel(i18n("Port forwards:"));
    form->addRow(m_portForwardsLabel, m_portForwardsEdit);
}

void NetworkDialog::connectFields()
{
    // The DHCP range and the forwards' guest addresses depend on the subnet.
    m_fieldsOf = {
        {m_nameEdit, {Field::Name}},
        {m_gatewayEdit, {Field::Gateway, Field::Dhcp, Field::PortForwards}},
        {m_prefixSpin, {Field::Gateway, Field::Dhcp, Field::PortForwards}},
        {m_dhcpStartEdit, {Field::Dhcp}},
        {m_dhcpEndEdit, {Field::Dhcp}},
        {m_domainEdit, {Field::Domain}},
        {m_portForwardsEdit, {Field::PortForwards}},
    };

    for (QLineEdit *edit : {m_nameEdit, m_gatewayEdit, m_dhcpStartEdit, m_dhcpEndEdit, m_domainEdit, m_portForwardsEdit}) {
        // Comes before textChanged().
        connect(edit, &QLineEdit::textEdited, this, [this, edit] {
            m_edited.insert(m_fieldsOf.value(edit).first());
        });
        connect(edit, &QLineEdit::textChanged, this, &NetworkDialog::refresh);
        connect(edit, &QLineEdit::editingFinished, this, [this, edit] {
            leave(m_fieldsOf.value(edit));
        });
    }
    // editingFinished() leaves out fields that were not changed.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *previous) {
        if (const auto it = m_fieldsOf.constFind(previous); it != m_fieldsOf.cend())
            leave(*it);
    });

    // These take effect at once.
    connect(m_prefixSpin, &QSpinBox::valueChanged, this, [this] {
        leave(m_fieldsOf.value(m_prefixSpin));
    });
    connect(m_dhcpCheck, &QCheckBox::toggled, this, [this] {
        leave({Field::Dhcp});
    });
    connect(m_dnsCheck, &QCheckBox::toggled, this, [this] {
        leave({Field::Domain});
    });
    for (QCheckBox *check : {m_natCheck, m_portForwardsCheck}) {
        connect(check, &QCheckBox::toggled, this, [this] {
            leave({Field::PortForwards});
        });
    }
}

VirtualNetwork NetworkDialog::network() const
{
    VirtualNetwork network = m_network;
    network.name = textOf(m_nameEdit);
    network.gateway = textOf(m_gatewayEdit);
    network.prefixLength = m_prefixSpin->value();
    network.enableDhcp = m_dhcpCheck->isChecked();
    network.dhcpRangeStart = textOf(m_dhcpStartEdit);
    network.dhcpRangeEnd = textOf(m_dhcpEndEdit);
    network.enableDns = m_dnsCheck->isChecked();
    network.dnsDomain = domain();
    network.enableNat = m_natCheck->isChecked();
    network.allowHostAccess = network.enableNat && m_hostAccessCheck->isChecked();

    network.portForwards.clear();
    if (network.enableNat && m_portForwardsCheck->isChecked()) {
        const QStringList entries = m_portForwardsEdit->text().split(u',');
        for (const QString &entry : entries) {
            if (const QString trimmed = entry.trimmed(); !trimmed.isEmpty())
                network.portForwards << trimmed;
        }
    }
    return network;
}

void NetworkDialog::leave(const QList<Field> &fields)
{
    for (const Field field : fields) {
        // Without an entry, the first one is still to come.
        if (field != Field::PortForwards || !textOf(m_portForwardsEdit).isEmpty())
            m_left.insert(field);
    }
    refresh();
}

void NetworkDialog::refresh()
{
    if (const auto net = subnet())
        m_subnetLabel->setText(i18n("Subnet: %1/%2", QHostAddress(net->network).toString(), m_prefixSpin->value()));
    else
        m_subnetLabel->setText(i18n("Subnet: (enter a valid IPv4 gateway)"));

    const bool dhcp = m_dhcpCheck->isChecked();
    for (QWidget *widget : {static_cast<QWidget *>(m_dhcpStartLabel),
                            static_cast<QWidget *>(m_dhcpStartEdit),
                            static_cast<QWidget *>(m_dhcpEndLabel),
                            static_cast<QWidget *>(m_dhcpEndEdit),
                            static_cast<QWidget *>(m_dnsCheck)})
        widget->setEnabled(dhcp);

    const bool dns = dhcp && m_dnsCheck->isChecked();
    m_domainLabel->setEnabled(dns);
    m_domainEdit->setEnabled(dns);
    m_domainEdit->setPlaceholderText(Utils::vmNameToHostname(textOf(m_nameEdit)) + u".internal"_s);
    const bool multicast = dns && Utils::isValidDnsDomain(domain()) && (domain() == u"local"_s || domain().endsWith(u".local"_s));
    m_domainHint->setText(multicast ? i18n("\".local\" is used by multicast DNS; guests will not ask this network's DNS server.") : QString());
    m_domainHint->setVisible(multicast);

    const bool nat = m_natCheck->isChecked();
    const bool portForwards = nat && m_portForwardsCheck->isChecked();
    m_hostAccessCheck->setEnabled(nat);
    m_portForwardsCheck->setEnabled(nat);
    m_portForwardsLabel->setEnabled(portForwards);
    m_portForwardsEdit->setEnabled(portForwards);

    updateProblems();
}

void NetworkDialog::updateProblems()
{
    const QList<Problem> current = problems();
    m_okButton->setEnabled(current.isEmpty());

    // The first one, unless another is about the field being edited.
    const Problem *shown = nullptr;
    for (const Problem &problem : current) {
        if (!m_left.contains(problem.field) && !(problem.whileTyping && m_edited.contains(problem.field)))
            continue;
        if (!shown || (problem.editor->hasFocus() && !shown->editor->hasFocus()))
            shown = &problem;
    }

    if (shown) {
        m_message->setText(shown->text);
        m_message->setToolTip(shown->text);
        if (!m_message->isVisible() || m_message->isHideAnimationRunning())
            m_message->animatedShow();
    } else if (m_message->isVisible() && !m_message->isHideAnimationRunning()) {
        m_message->animatedHide();
    }
}

std::optional<NetworkDialog::Subnet> NetworkDialog::subnet() const
{
    const auto gateway = ipv4(textOf(m_gatewayEdit));
    if (!gateway)
        return std::nullopt;
    const quint32 mask = 0xffffffffu << (32 - m_prefixSpin->value());
    return Subnet{*gateway, *gateway & mask, *gateway | ~mask};
}

QString NetworkDialog::domain() const
{
    return textOf(m_domainEdit).toLower();
}

QList<NetworkDialog::Problem> NetworkDialog::problems() const
{
    QList<Problem> problems;
    for (const auto &problem : {nameProblem(), gatewayProblem(), dhcpProblem(), domainProblem(), portForwardsProblem()}) {
        if (problem)
            problems << *problem;
    }
    return problems;
}

std::optional<NetworkDialog::Problem> NetworkDialog::nameProblem() const
{
    if (m_mode == Mode::Edit)
        return std::nullopt;

    const QString name = textOf(m_nameEdit);
    if (QString error; !Utils::isValidNetworkName(name, &error))
        return Problem{Field::Name, m_nameEdit, error};
    const bool taken = std::any_of(m_others.cbegin(), m_others.cend(), [&name](const VirtualNetwork &other) {
        return other.name == name;
    });
    if (taken)
        return Problem{Field::Name, m_nameEdit, i18n("A virtual network named '%1' already exists.", name), true};
    return std::nullopt;
}

std::optional<NetworkDialog::Problem> NetworkDialog::gatewayProblem() const
{
    const auto net = subnet();
    if (!net)
        return Problem{Field::Gateway, m_gatewayEdit, i18n("Enter a valid IPv4 gateway address.")};
    if (!net->hasUsableGateway())
        return Problem{Field::Gateway, m_gatewayEdit, i18n("The gateway must be a usable host address in its subnet."), true};

    const bool taken = std::any_of(m_others.cbegin(), m_others.cend(), [&net](const VirtualNetwork &other) {
        return ipv4(other.gateway) == net->gateway;
    });
    if (taken) {
        const QString address = QHostAddress(net->gateway).toString();
        return Problem{Field::Gateway, m_gatewayEdit, i18n("Gateway %1 is already used by another virtual network.", address), true};
    }
    return std::nullopt;
}

std::optional<NetworkDialog::Problem> NetworkDialog::dhcpProblem() const
{
    const auto net = subnet();
    if (!m_dhcpCheck->isChecked() || !net || !net->hasUsableGateway())
        return std::nullopt;

    const QString startText = textOf(m_dhcpStartEdit);
    const QString endText = textOf(m_dhcpEndEdit);
    if (startText.isEmpty() && endText.isEmpty()) {
        // As VirtualNetworkManager::startNetwork() picks it.
        const quint64 autoStart = quint64(net->network) + 100;
        const quint64 autoEnd = std::min(quint64(net->network) + 200, quint64(net->broadcast) - 1);
        if (autoStart > autoEnd)
            return Problem{Field::Dhcp, m_dhcpStartEdit, i18n("No automatic DHCP range fits this subnet. Enter a range manually or disable DHCP.")};
        if (autoStart <= net->gateway && net->gateway <= autoEnd)
            return Problem{Field::Dhcp, m_dhcpStartEdit, i18n("The automatic DHCP range includes the gateway. Enter a range manually.")};
        return std::nullopt;
    }
    if (startText.isEmpty() || endText.isEmpty()) {
        return Problem{Field::Dhcp,
                       startText.isEmpty() ? m_dhcpStartEdit : m_dhcpEndEdit,
                       i18n("Enter both DHCP range addresses or leave both empty for an automatic range.")};
    }

    const auto start = ipv4(startText);
    const auto end = ipv4(endText);
    if (!start || !end)
        return Problem{Field::Dhcp, start ? m_dhcpEndEdit : m_dhcpStartEdit, i18n("Enter valid IPv4 addresses for the DHCP range.")};

    QLineEdit *editor = m_dhcpStartEdit->hasFocus() ? m_dhcpStartEdit : m_dhcpEndEdit;
    if (*start > *end)
        return Problem{Field::Dhcp, editor, i18n("The DHCP range start must not be after its end."), true};
    if (*start <= net->network || *end >= net->broadcast) {
        return Problem{Field::Dhcp,
                       editor,
                       i18n("The DHCP range must be inside the gateway's subnet (%1/%2).", QHostAddress(net->network).toString(), m_prefixSpin->value()),
                       true};
    }
    if (*start <= net->gateway && net->gateway <= *end)
        return Problem{Field::Dhcp, editor, i18n("The DHCP range must not include the gateway address."), true};
    return std::nullopt;
}

std::optional<NetworkDialog::Problem> NetworkDialog::domainProblem() const
{
    if (!m_dhcpCheck->isChecked() || !m_dnsCheck->isChecked() || domain().isEmpty() || Utils::isValidDnsDomain(domain()))
        return std::nullopt;
    return Problem{Field::Domain, m_domainEdit, i18n("Not a valid DNS domain name.")};
}

std::optional<NetworkDialog::Problem> NetworkDialog::portForwardsProblem() const
{
    const auto net = subnet();
    bool outside = false;
    const QStringList entries = network().portForwards;
    for (const QString &entry : entries) {
        const auto forward = VirtualNetwork::PortForward::fromString(entry);
        if (!forward) {
            return Problem{Field::PortForwards,
                           m_portForwardsEdit,
                           i18n("The port forwarding configuration is invalid. Use entries in the form protocol/hostPort:guestIp:guestPort.")};
        }
        if (net && (forward->guestAddress <= net->network || forward->guestAddress >= net->broadcast))
            outside = true;
    }
    if (!outside)
        return std::nullopt;
    return Problem{Field::PortForwards,
                   m_portForwardsEdit,
                   i18n("The guest addresses of the port forwards must be inside the gateway's subnet (%1/%2).",
                        QHostAddress(net->network).toString(),
                        m_prefixSpin->value())};
}
