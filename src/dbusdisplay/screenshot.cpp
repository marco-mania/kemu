/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "screenshot.h"

#include <QDateTime>
#include <QFileDialog>
#include <QMessageBox>
#include <QStandardPaths>

#include <KLocalizedString>

using namespace Qt::StringLiterals;

namespace
{
void warn(QWidget *parent, const QString &title, const QString &text)
{
    auto *box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}
} // namespace

void saveScreenshotInteractively(QWidget *parent, const QImage &image, const QString &baseName, std::function<void(const QString &)> saved)
{
    if (image.isNull()) {
        warn(parent, i18n("Screenshot Failed"), i18n("Could not capture the guest display."));
        return;
    }

    const QString picturesDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    auto *dialog = new QFileDialog(parent, i18n("Save Screenshot"), picturesDir, i18n("PNG Image (*.png);;JPEG Image (*.jpg *.jpeg)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->selectFile(u"%1_%2.png"_s.arg(baseName, QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss"_s)));
    QObject::connect(dialog, &QFileDialog::fileSelected, dialog, [dialog, image, saved = std::move(saved)](const QString &filePath) {
        const QByteArray format = filePath.endsWith(u".jpg"_s, Qt::CaseInsensitive) || filePath.endsWith(u".jpeg"_s, Qt::CaseInsensitive) ? "JPEG" : "PNG";
        if (!image.save(filePath, format.constData())) {
            warn(dialog->parentWidget(), i18n("Error"), i18n("Failed to save screenshot to %1", filePath));
            return;
        }
        if (saved)
            saved(filePath);
    });
    dialog->open();
}
