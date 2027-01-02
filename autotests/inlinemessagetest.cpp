/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>
#include <QVBoxLayout>

#include "widgets/inlinemessage.h"

using namespace Qt::StringLiterals;

class InlineMessageTest : public QObject
{
    Q_OBJECT

public:
    // QTEST_MAIN finds it only here.
    static void initMain()
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

private Q_SLOTS:
    void heightFollowsWidth()
    {
        QWidget window;
        auto *layout = new QVBoxLayout(&window);
        auto *message = InlineMessage::create(KMessageWidget::Information, &window);
        message->setText(u"A text of several words "_s.repeated(10));
        layout->addWidget(message);
        layout->addStretch();
        window.resize(600, 600);
        window.show();
        QVERIFY(message->isHidden());
        message->show();

        const auto fits = [message] {
            return message->height() == message->heightForWidth(message->width());
        };
        QTRY_VERIFY(fits());
        const int height = message->height();

        window.resize(300, 600);
        QTRY_VERIFY(fits());
        QVERIFY(message->height() > height);

        window.resize(600, 600);
        QTRY_VERIFY(fits());
        QCOMPARE(message->height(), height);
    }
};

QTEST_MAIN(InlineMessageTest)

#include "inlinemessagetest.moc"
