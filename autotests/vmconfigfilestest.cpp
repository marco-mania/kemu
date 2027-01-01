/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QJsonDocument>
#include <QPixmap>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include "utils/vmconfig.h"

#include <csignal>

#include <sys/resource.h>

using namespace Qt::StringLiterals;

class VmConfigFilesTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_tmp;
    QDir m_dir;

    VMConfig saved() const
    {
        QFile file(m_dir.filePath(u"config.json"_s));
        return file.open(QIODevice::ReadOnly) ? VMConfig::fromJson(QJsonDocument::fromJson(file.readAll()).object()) : VMConfig{};
    }

private Q_SLOTS:
    void init()
    {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        m_dir = QDir(m_tmp->path());
    }

    void savesAndReplaces()
    {
        VMConfig config;
        config.setName(u"debian"_s);
        config.setRamMb(8192);
        QVERIFY(config.save(m_dir));
        QCOMPARE(saved().ramMb(), 8192);

        config.setRamMb(2048);
        QVERIFY(config.save(m_dir));
        QCOMPARE(saved().ramMb(), 2048);
        QCOMPARE(m_dir.entryList(QDir::Files | QDir::Hidden), QStringList{u"config.json"_s});
    }

    void keepsTheFileWithoutRoom()
    {
        VMConfig config;
        config.setName(u"debian"_s);
        config.setRamMb(8192);
        QVERIFY(config.save(m_dir));

        // Files may not grow past 1000 bytes, as on a disk that is full.
        rlimit before{};
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &before), 0);
        const auto handler = std::signal(SIGXFSZ, SIG_IGN);
        const auto restore = qScopeGuard([&before, handler] {
            setrlimit(RLIMIT_FSIZE, &before);
            std::signal(SIGXFSZ, handler);
        });
        const rlimit limit{1000, before.rlim_max};
        QCOMPARE(setrlimit(RLIMIT_FSIZE, &limit), 0);

        config.setRamMb(2048);
        QString error;
        QVERIFY(!config.save(m_dir, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(saved().name(), u"debian"_s);
        QCOMPARE(saved().ramMb(), 8192);
        QCOMPARE(m_dir.entryList(QDir::Files | QDir::Hidden), QStringList{u"config.json"_s});
    }

    // Loaded and saved again without having been shown, as after a disk job.
    void keepsACustomIcon()
    {
        const QString path = m_dir.filePath(VMConfig::customIconFileName());
        QPixmap red(64, 64);
        red.fill(Qt::red);
        QVERIFY(red.save(path));

        VMConfig config = VMConfig::fromJson({{u"icon_source"_s, u"custom"_s}});
        QVERIFY(config.loadCustomIcon(m_dir));
        QVERIFY(config.saveCustomIcon(m_dir));
        const QImage saved(path);
        QVERIFY(!saved.isNull());
        QCOMPARE(saved.pixelColor(saved.rect().center()), QColor(Qt::red));
    }

    void failsWithoutAFolder()
    {
        QString error;
        QVERIFY(!VMConfig().save(QDir(m_dir.filePath(u"missing"_s)), &error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_MAIN(VmConfigFilesTest)

#include "vmconfigfilestest.moc"
