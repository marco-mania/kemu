/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "agentmediumdialog.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <KLocalizedString>
#include <KMessageWidget>

#include "utils/guestagentmedium.h"
#include "widgets/commandbox.h"
#include "widgets/inlinemessage.h"

AgentMediumDialog::AgentMediumDialog(const QString &vmName, const QString &mediumVersion, const QString &guestVersion, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(i18nc("@title:window", "kemu-agent CD Image"));

    auto *intro = new QLabel(i18n("The CD drive of '%1' holds kemu-agent %2. To install the agent, open a terminal in the guest and run the command "
                                  "that fits it:",
                                  vmName,
                                  mediumVersion),
                             this);
    intro->setTextFormat(Qt::PlainText);
    intro->setWordWrap(true);

    auto *layout = new QVBoxLayout(this);

    // 1, 0 or -1 as the disc is newer than, the same as or older than what
    // the guest runs. The installer leaves the same version alone and refuses
    // an older one: then the commands below change nothing, and that comes
    // first.
    const int disc = guestVersion.isEmpty() ? 1 : GuestAgentMedium::compareVersions(mediumVersion, guestVersion);
    if (disc != 1) {
        const QString text = disc == 0 ? i18n("The guest runs kemu-agent %1 already, the version on this disc. The installer leaves it as it is; add "
                                               "--reinstall to the command to install it again.",
                                               guestVersion)
                                        : i18n("The guest runs kemu-agent %1, which is newer than the %2 on this disc. The installer keeps it; add "
                                               "--allow-downgrade to the command to install the older one.",
                                               guestVersion,
                                               mediumVersion);
        auto *warning = new KMessageWidget(text, this);
        InlineMessage::setType(warning, KMessageWidget::Warning);
        warning->setCloseButtonVisible(false);
        warning->setWordWrap(true);
        layout->addWidget(warning);
    }
    layout->addWidget(intro);

    const int groupSpacing = fontMetrics().height() / 2;
    const auto addCommand = [this, layout, groupSpacing](const QString &systems, const QString &command) {
        layout->addSpacing(groupSpacing);
        layout->addWidget(new QLabel(systems, this));
        layout->addWidget(new CommandBox(command, this));
    };
    addCommand(i18n("Fedora, openSUSE, Arch and most others:"), GuestAgentMedium::installCommand());
    addCommand(i18n("Debian, Ubuntu and their derivatives:"), GuestAgentMedium::debianInstallCommand());
    addCommand(i18n("If the guest has not mounted the disc:"), GuestAgentMedium::mountAndInstallCommand());
    layout->addSpacing(groupSpacing);

    if (!guestVersion.isEmpty() && disc == 1) {
        auto *note = new QLabel(i18n("The guest runs kemu-agent %1; the installer updates it to %2.", guestVersion, mediumVersion), this);
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        layout->addWidget(note);
    }

    // Always there, so the dialog looks the same every time.
    auto *hint = new KMessageWidget(i18n("The guest shares the clipboard of the host only once kemu-agent runs there. Until then, type the command "
                                         "in the guest."),
                                    this);
    InlineMessage::setType(hint, KMessageWidget::Information);
    hint->setCloseButtonVisible(false);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addStretch();
    layout->addWidget(buttons);

    // Otherwise the first command would take the focus, with a text cursor
    // in it and its copy button showing.
    buttons->button(QDialogButtonBox::Close)->setFocus();
}
