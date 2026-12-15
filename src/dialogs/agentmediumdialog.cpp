/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "agentmediumdialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QEnterEvent>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <KLocalizedString>
#include <KMessageWidget>

#include "utils/guestagentmedium.h"
#include "widgets/inlinemessage.h"

using namespace Qt::StringLiterals;

namespace
{

// A shell command set off like a terminal, in the colours of the theme. The
// copy button keeps its room while hidden, so nothing moves when it shows.
class CommandBox : public QFrame
{
public:
    CommandBox(const QString &command, QWidget *parent)
        : QFrame(parent)
    {
        setFrameShape(QFrame::StyledPanel);
        setBackgroundRole(QPalette::AlternateBase);
        setAutoFillBackground(true);

        auto *text = new QLabel(command, this);
        text->setTextFormat(Qt::PlainText);
        text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        // Reachable with Tab, which brings up the button as well.
        text->setFocusPolicy(Qt::StrongFocus);

        m_copy = new QToolButton(this);
        m_copy->setAutoRaise(true);
        m_copy->setIcon(QIcon::fromTheme(u"edit-copy"_s));
        // Shown in place of the icon where the theme lacks it.
        m_copy->setText(i18nc("@action:button", "Copy"));
        m_copy->setToolTip(i18nc("@info:tooltip", "Copy the command"));
        m_copy->setAccessibleName(i18nc("@action:button", "Copy %1", command));
        QSizePolicy keepRoom = m_copy->sizePolicy();
        keepRoom.setRetainSizeWhenHidden(true);
        m_copy->setSizePolicy(keepRoom);
        m_copy->hide();
        connect(m_copy, &QToolButton::clicked, this, [this, command] {
            QGuiApplication::clipboard()->setText(command);
            // Confirms the copy for a moment.
            m_copy->setIcon(QIcon::fromTheme(u"dialog-ok-apply"_s));
            QTimer::singleShot(1500, m_copy, [this] {
                m_copy->setIcon(QIcon::fromTheme(u"edit-copy"_s));
            });
        });

        const int margin = text->fontMetrics().height() / 3;
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(margin, 0, 0, 0);
        layout->setSpacing(margin);
        layout->addWidget(text, 1);
        layout->addWidget(m_copy);

        connect(qApp, &QApplication::focusChanged, this, [this] {
            updateCopy();
        });
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        m_hovered = true;
        updateCopy();
        QFrame::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        m_hovered = false;
        updateCopy();
        QFrame::leaveEvent(event);
    }

private:
    void updateCopy()
    {
        m_copy->setVisible(m_hovered || isAncestorOf(QApplication::focusWidget()));
    }

    QToolButton *m_copy = nullptr;
    bool m_hovered = false;
};

} // namespace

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
