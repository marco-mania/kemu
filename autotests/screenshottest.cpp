/*
 * SPDX-FileCopyrightText: 2026 KEMU contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QFileDialog>
#include <QImageReader>
#include <QMessageBox>
#include <QPointer>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <memory>

#include "dbusdisplay/screenshot.h"

using namespace Qt::StringLiterals;

class ScreenshotTest : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    }

private:
    static QImage guestFrame()
    {
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        return image;
    }

    struct Saved {
        bool called = false;
        QString path;
    };

    // The viewer window goes away when the VM exits, so nothing may wait for
    // the user inside the call. False if it did; the dialog is closed then.
    static bool startSaving(QWidget *parent, const QImage &image, const std::shared_ptr<Saved> &saved)
    {
        auto inCall = std::make_shared<bool>(true);
        auto blocked = std::make_shared<bool>(false);
        QTimer::singleShot(0, parent, [parent, inCall, blocked] {
            if (!*inCall)
                return;
            *blocked = true;
            if (auto *dialog = parent->findChild<QDialog *>())
                dialog->reject();
        });
        saveScreenshotInteractively(parent, image, u"Guest"_s, [saved](const QString &path) {
            saved->called = true;
            saved->path = path;
        });
        *inCall = false;
        return !*blocked;
    }

private Q_SLOTS:
    void returnsWhileDialogIsOpen()
    {
        QWidget parent;
        parent.show();
        auto saved = std::make_shared<Saved>();
        QVERIFY(startSaving(&parent, guestFrame(), saved));

        auto *dialog = parent.findChild<QFileDialog *>();
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());
        QCOMPARE(dialog->acceptMode(), QFileDialog::AcceptSave);
        const QString suggested = QFileInfo(dialog->selectedFiles().value(0)).fileName();
        QVERIFY2(suggested.startsWith(u"Guest_"_s) && suggested.endsWith(u".png"_s), qPrintable(suggested));
        QVERIFY(!saved->called);
    }

    void savesInTheFormatOfTheExtension_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("format");
        QTest::newRow("png") << u"shot.png"_s << QByteArray("png");
        QTest::newRow("jpg") << u"shot.jpg"_s << QByteArray("jpeg");
        QTest::newRow("JPEG") << u"shot.JPEG"_s << QByteArray("jpeg");
    }

    void savesInTheFormatOfTheExtension()
    {
        QFETCH(QString, name);
        QFETCH(QByteArray, format);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QWidget parent;
        parent.show();
        auto saved = std::make_shared<Saved>();
        QVERIFY(startSaving(&parent, guestFrame(), saved));

        QPointer<QFileDialog> dialog = parent.findChild<QFileDialog *>();
        QVERIFY(dialog);
        dialog->selectFile(dir.filePath(name));
        static_cast<QDialog *>(dialog)->accept(); // protected in QFileDialog

        QVERIFY(saved->called);
        QCOMPARE(saved->path, dir.filePath(name));
        QImageReader reader(saved->path);
        QCOMPARE(reader.format(), format);
        QCOMPARE(reader.size(), guestFrame().size());
        QTRY_VERIFY(!dialog);
    }

    void parentDeletedWhileDialogIsOpen()
    {
        auto *parent = new QWidget;
        parent->show();
        auto saved = std::make_shared<Saved>();
        QVERIFY(startSaving(parent, guestFrame(), saved));
        QPointer<QFileDialog> dialog = parent->findChild<QFileDialog *>();
        QVERIFY(dialog);

        // As the viewer is torn down when QEMU goes away.
        parent->close();
        parent->deleteLater();
        QTRY_VERIFY(!dialog);
        QVERIFY(!saved->called);
    }

    void reportsAFrameThatCouldNotBeCaptured()
    {
        QWidget parent;
        parent.show();
        auto saved = std::make_shared<Saved>();
        QVERIFY(startSaving(&parent, QImage(), saved));

        QVERIFY(!parent.findChild<QFileDialog *>());
        QPointer<QMessageBox> box = parent.findChild<QMessageBox *>();
        QVERIFY(box);
        QVERIFY(box->isVisible());
        box->close();
        QTRY_VERIFY(!box);
        QVERIFY(!saved->called);
    }

    void reportsAFileThatCouldNotBeWritten()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QWidget parent;
        parent.show();
        auto saved = std::make_shared<Saved>();
        QVERIFY(startSaving(&parent, guestFrame(), saved));

        auto *dialog = parent.findChild<QFileDialog *>();
        QVERIFY(dialog);
        Q_EMIT dialog->fileSelected(dir.filePath(u"missing/shot.png"_s));

        QVERIFY(!saved->called);
        auto *box = parent.findChild<QMessageBox *>();
        QVERIFY(box);
        QVERIFY(box->isVisible());
    }
};

QTEST_MAIN(ScreenshotTest)
#include "screenshottest.moc"
