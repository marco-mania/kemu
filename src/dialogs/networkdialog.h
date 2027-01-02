/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDialog>
#include <QHash>
#include <QList>
#include <QSet>

#include <optional>

#include "utils/virtualnetwork.h"

class KMessageWidget;
class QCheckBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

/**
 * @brief The settings of a virtual network.
 *
 * OK needs settings that work. What is wrong with them shows once the user is
 * done with a field, and some of it already while typing.
 */
class NetworkDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Mode {
        Add,
        Edit
    };

    /// @p existing are all networks, the edited one included.
    NetworkDialog(Mode mode, const VirtualNetwork &network, const QList<VirtualNetwork> &existing, QWidget *parent = nullptr);
    ~NetworkDialog() override;

    /// The network as entered.
    [[nodiscard]] VirtualNetwork network() const;

private:
    enum class Field {
        Name,
        Gateway,
        Dhcp,
        Domain,
        PortForwards
    };

    struct Problem {
        Field field;
        QWidget *editor = nullptr;
        QString text;
        bool whileTyping = false; // does not wait until the field is left
    };

    struct Subnet {
        quint32 gateway = 0;
        quint32 network = 0;
        quint32 broadcast = 0;

        [[nodiscard]] bool hasUsableGateway() const
        {
            return gateway != network && gateway != broadcast;
        }
    };

    void addAddressRows(QFormLayout *form);
    void addDhcpRows(QFormLayout *form);
    void addDnsRows(QFormLayout *form);
    void addNatRows(QFormLayout *form);
    void connectFields();

    /// The user is done with @p fields: their problems may show.
    void leave(const QList<Field> &fields);
    /// Brings everything in line with what is entered.
    void refresh();
    void updateProblems();

    /// Empty without a valid gateway address.
    [[nodiscard]] std::optional<Subnet> subnet() const;
    [[nodiscard]] QString domain() const;
    /// In the order of the fields.
    [[nodiscard]] QList<Problem> problems() const;
    [[nodiscard]] std::optional<Problem> nameProblem() const;
    [[nodiscard]] std::optional<Problem> gatewayProblem() const;
    [[nodiscard]] std::optional<Problem> dhcpProblem() const;
    [[nodiscard]] std::optional<Problem> domainProblem() const;
    [[nodiscard]] std::optional<Problem> portForwardsProblem() const;

    const Mode m_mode;
    const VirtualNetwork m_network;
    QList<VirtualNetwork> m_others;

    QSet<Field> m_edited;
    QSet<Field> m_left;
    /// What each editor is about; leaving it is leaving these fields.
    QHash<QWidget *, QList<Field>> m_fieldsOf;

    KMessageWidget *m_message = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    QLineEdit *m_gatewayEdit = nullptr;
    QSpinBox *m_prefixSpin = nullptr;
    QLabel *m_subnetLabel = nullptr;
    QCheckBox *m_dhcpCheck = nullptr;
    QLabel *m_dhcpStartLabel = nullptr;
    QLineEdit *m_dhcpStartEdit = nullptr;
    QLabel *m_dhcpEndLabel = nullptr;
    QLineEdit *m_dhcpEndEdit = nullptr;
    QCheckBox *m_dnsCheck = nullptr;
    QLabel *m_domainLabel = nullptr;
    QLineEdit *m_domainEdit = nullptr;
    QLabel *m_domainHint = nullptr;
    QCheckBox *m_natCheck = nullptr;
    QCheckBox *m_hostAccessCheck = nullptr;
    QCheckBox *m_portForwardsCheck = nullptr;
    QLabel *m_portForwardsLabel = nullptr;
    QLineEdit *m_portForwardsEdit = nullptr;
    QPushButton *m_okButton = nullptr;
};
