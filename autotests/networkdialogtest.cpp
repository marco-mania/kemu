/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>

#include <KMessageWidget>

#include <memory>

#include "dialogs/networkdialog.h"

using namespace Qt::StringLiterals;

class NetworkDialogTest : public QObject
{
    Q_OBJECT

private:
    static VirtualNetwork lab()
    {
        VirtualNetwork network;
        network.name = u"lab"_s;
        network.gateway = u"10.0.0.1"_s;
        return network;
    }

    // Plasma adds access keys to the labels.
    static QLineEdit *edit(const NetworkDialog &dialog, const QString &label)
    {
        const auto *form = qobject_cast<QFormLayout *>(dialog.layout());
        for (QLineEdit *edit : dialog.findChildren<QLineEdit *>()) {
            const auto *formLabel = qobject_cast<QLabel *>(form->labelForField(edit));
            if (formLabel && formLabel->text().remove(u'&') == label)
                return edit;
        }
        return nullptr;
    }

    static QCheckBox *check(const NetworkDialog &dialog, const QString &text)
    {
        for (QCheckBox *check : dialog.findChildren<QCheckBox *>()) {
            if (check->text().remove(u'&') == text)
                return check;
        }
        return nullptr;
    }

    static bool isAcceptable(const NetworkDialog &dialog)
    {
        return dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->isEnabled();
    }

    // Empty while there is none.
    static QString message(const NetworkDialog &dialog)
    {
        const auto *message = dialog.findChild<KMessageWidget *>();
        return message->isVisible() && !message->isHideAnimationRunning() ? message->text() : QString();
    }

public:
    // QTEST_MAIN finds it only here.
    static void initMain()
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

private Q_SLOTS:
    void keepsWhatItDoesNotChange()
    {
        VirtualNetwork network = lab();
        network.prefixLength = 16;
        network.dhcpRangeStart = u"10.0.1.1"_s;
        network.dhcpRangeEnd = u"10.0.1.9"_s;
        network.dnsDomain = u"lab.example"_s;
        network.allowHostAccess = true;
        network.portForwards = {u"tcp/8080:10.0.1.1:80"_s, u"udp/53:10.0.1.2:53"_s};

        const NetworkDialog dialog(NetworkDialog::Mode::Edit, network, {network});
        QVERIFY(isAcceptable(dialog));
        const VirtualNetwork result = dialog.network();
        QCOMPARE(result.name, network.name);
        QCOMPARE(result.gateway, network.gateway);
        QCOMPARE(result.prefixLength, network.prefixLength);
        QCOMPARE(result.enableDhcp, network.enableDhcp);
        QCOMPARE(result.dhcpRangeStart, network.dhcpRangeStart);
        QCOMPARE(result.dhcpRangeEnd, network.dhcpRangeEnd);
        QCOMPARE(result.enableDns, network.enableDns);
        QCOMPARE(result.dnsDomain, network.dnsDomain);
        QCOMPARE(result.enableNat, network.enableNat);
        QCOMPARE(result.allowHostAccess, network.allowHostAccess);
        QCOMPARE(result.portForwards, network.portForwards);
    }

    // Without NAT, nothing from the host reaches the network.
    void isolatedNetwork()
    {
        VirtualNetwork network = lab();
        network.allowHostAccess = true;
        network.portForwards = {u"tcp/8080:10.0.0.9:80"_s};

        const NetworkDialog dialog(NetworkDialog::Mode::Edit, network, {network});
        check(dialog, u"Enable NAT (Internet access)"_s)->click();
        QVERIFY(!check(dialog, u"Allow access to host services"_s)->isEnabled());
        QVERIFY(!edit(dialog, u"Port forwards:"_s)->isEnabled());
        const VirtualNetwork result = dialog.network();
        QVERIFY(!result.enableNat);
        QVERIFY(!result.allowHostAccess);
        QVERIFY(result.portForwards.isEmpty());
    }

    void acceptsOnlyWhatWorks_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("gateway");
        QTest::addColumn<int>("prefix");
        QTest::addColumn<QString>("start");
        QTest::addColumn<QString>("end");
        QTest::addColumn<QString>("domain");
        QTest::addColumn<bool>("acceptable");

        const QString none;
        const QString name = u"new"_s;
        const QString gateway = u"10.1.0.1"_s;
        QTest::newRow("automatic range") << name << gateway << 24 << none << none << none << true;
        QTest::newRow("no name") << none << gateway << 24 << none << none << none << false;
        QTest::newRow("name in use") << u"lab"_s << gateway << 24 << none << none << none << false;
        QTest::newRow("name as a path") << u"a/b"_s << gateway << 24 << none << none << none << false;
        QTest::newRow("no gateway") << name << none << 24 << none << none << none << false;
        QTest::newRow("IPv6 gateway") << name << u"fe80::1"_s << 24 << none << none << none << false;
        QTest::newRow("gateway in use") << name << u"10.0.0.1"_s << 24 << none << none << none << false;
        QTest::newRow("gateway is the subnet") << name << u"10.1.0.0"_s << 24 << none << none << none << false;
        QTest::newRow("gateway is the broadcast address") << name << u"10.1.0.255"_s << 24 << none << none << none << false;
        QTest::newRow("same address, larger subnet") << name << u"10.1.0.255"_s << 16 << none << none << none << true;
        QTest::newRow("no automatic range fits") << name << gateway << 26 << none << none << none << false;
        QTest::newRow("gateway in the automatic range") << name << u"10.1.0.150"_s << 24 << none << none << none << false;
        QTest::newRow("range") << name << gateway << 26 << u"10.1.0.2"_s << u"10.1.0.62"_s << none << true;
        QTest::newRow("range of one address") << name << gateway << 30 << u"10.1.0.2"_s << u"10.1.0.2"_s << none << true;
        QTest::newRow("range without an end") << name << gateway << 24 << u"10.1.0.2"_s << none << none << false;
        QTest::newRow("range backwards") << name << gateway << 24 << u"10.1.0.9"_s << u"10.1.0.2"_s << none << false;
        QTest::newRow("range up to the broadcast address") << name << gateway << 26 << u"10.1.0.2"_s << u"10.1.0.63"_s << none << false;
        QTest::newRow("range from another subnet") << name << gateway << 24 << u"10.2.0.2"_s << u"10.2.0.9"_s << none << false;
        QTest::newRow("range with the gateway") << name << u"10.1.0.5"_s << 24 << u"10.1.0.2"_s << u"10.1.0.9"_s << none << false;
        QTest::newRow("domain") << name << gateway << 24 << none << none << u"Lab.Example"_s << true;
        QTest::newRow("not a domain") << name << gateway << 24 << none << none << u"lab example"_s << false;
    }

    void acceptsOnlyWhatWorks()
    {
        QFETCH(const QString, name);
        QFETCH(const QString, gateway);
        QFETCH(const int, prefix);
        QFETCH(const QString, start);
        QFETCH(const QString, end);
        QFETCH(const QString, domain);

        const NetworkDialog dialog(NetworkDialog::Mode::Add, {}, {lab()});
        edit(dialog, u"Name:"_s)->setText(name);
        edit(dialog, u"Gateway:"_s)->setText(gateway);
        dialog.findChild<QSpinBox *>()->setValue(prefix);
        edit(dialog, u"DHCP range start:"_s)->setText(start);
        edit(dialog, u"DHCP range end:"_s)->setText(end);
        edit(dialog, u"DNS domain:"_s)->setText(domain);
        QTEST(isAcceptable(dialog), "acceptable");

        // Without DHCP, neither its range nor the DNS domain counts.
        if (!start.isEmpty() || !domain.isEmpty()) {
            check(dialog, u"Enable DHCP"_s)->click();
            QVERIFY(isAcceptable(dialog));
        }
    }

    void portForwards_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("entries"); // none if the text is not acceptable

        QTest::newRow("one") << u"tcp/8080:10.0.0.2:80"_s << QStringList{u"tcp/8080:10.0.0.2:80"_s};
        QTest::newRow("several") << u" tcp/1:10.0.0.2:65535,UDP/53:10.0.0.3:53 , "_s << QStringList{u"tcp/1:10.0.0.2:65535"_s, u"UDP/53:10.0.0.3:53"_s};
        QTest::newRow("no protocol") << u"8080:10.0.0.2:80"_s << QStringList();
        QTest::newRow("empty protocol") << u"/8080:10.0.0.2:80"_s << QStringList();
        QTest::newRow("unknown protocol") << u"sctp/8080:10.0.0.2:80"_s << QStringList();
        QTest::newRow("no guest address") << u"tcp/8080:80"_s << QStringList();
        QTest::newRow("host name") << u"tcp/8080:guest:80"_s << QStringList();
        QTest::newRow("IPv6") << u"tcp/8080:::1:80"_s << QStringList();
        QTest::newRow("port 0") << u"tcp/0:10.0.0.2:80"_s << QStringList();
        QTest::newRow("port too large") << u"tcp/8080:10.0.0.2:65536"_s << QStringList();
        QTest::newRow("negative port") << u"tcp/-1:10.0.0.2:80"_s << QStringList();
        QTest::newRow("no port") << u"tcp/:10.0.0.2:"_s << QStringList();
        QTest::newRow("too much") << u"tcp/8080:10.0.0.2:80:1"_s << QStringList();
        QTest::newRow("second one wrong") << u"tcp/8080:10.0.0.2:80, nonsense"_s << QStringList();
    }

    void portForwards()
    {
        QFETCH(const QString, text);
        QFETCH(const QStringList, entries);

        const NetworkDialog dialog(NetworkDialog::Mode::Edit, lab(), {lab()});
        check(dialog, u"Enable port forwarding"_s)->click();
        QVERIFY(isAcceptable(dialog));
        edit(dialog, u"Port forwards:"_s)->setText(text);
        QCOMPARE(isAcceptable(dialog), !entries.isEmpty());
        if (!entries.isEmpty())
            QCOMPARE(dialog.network().portForwards, entries);

        check(dialog, u"Enable port forwarding"_s)->click();
        QVERIFY(isAcceptable(dialog));
        QVERIFY(dialog.network().portForwards.isEmpty());
    }

    // The guest addresses go with the subnet, also when that changes later.
    void portForwardsStayInSubnet()
    {
        VirtualNetwork network = lab();
        network.portForwards = {u"tcp/8080:10.0.0.9:80"_s, u"tcp/8081:10.0.0.254:80"_s};
        NetworkDialog dialog(NetworkDialog::Mode::Edit, network, {network});
        dialog.show();
        dialog.activateWindow();
        QVERIFY(isAcceptable(dialog));

        QLineEdit *gateway = edit(dialog, u"Gateway:"_s);
        gateway->setFocus();
        QTRY_VERIFY(gateway->hasFocus());
        gateway->selectAll();
        QTest::keyClicks(gateway, u"10.7.0.1"_s);
        QVERIFY(!isAcceptable(dialog));
        edit(dialog, u"Name:"_s)->setFocus();
        QVERIFY(message(dialog).contains(u"(10.7.0.0/24)"_s));

        auto *prefix = dialog.findChild<QSpinBox *>();
        prefix->setValue(8);
        QVERIFY(isAcceptable(dialog));
        QCOMPARE(message(dialog), QString());

        QLineEdit *forwards = edit(dialog, u"Port forwards:"_s);
        for (const QString &address : {u"10.0.0.0"_s, u"10.255.255.255"_s, u"11.0.0.9"_s, u"9.0.0.9"_s}) {
            forwards->setText(u"tcp/8080:%1:80"_s.arg(address));
            QVERIFY2(!isAcceptable(dialog), qPrintable(address));
        }
        check(dialog, u"Enable port forwarding"_s)->click();
        QVERIFY(isAcceptable(dialog));
    }

    void portForwardFromString()
    {
        const auto forward = VirtualNetwork::PortForward::fromString(u"udp/5353:10.1.0.3:53"_s);
        QVERIFY(forward);
        QVERIFY(forward->udp);
        QCOMPARE(forward->hostPort, 5353);
        QCOMPARE(forward->guestAddress, 0x0a010003u);
        QCOMPARE(forward->guestPort, 53);
        QVERIFY(!VirtualNetwork::PortForward::fromString(u"tcp/5353:10.1.0.3:53"_s)->udp);
    }

    // Otherwise OK would be off without a word.
    void saysWhatIsWrongWithStoredSettings()
    {
        VirtualNetwork network = lab();
        network.portForwards = {u"nonsense"_s};
        NetworkDialog dialog(NetworkDialog::Mode::Edit, network, {network});
        dialog.show();
        QVERIFY(!isAcceptable(dialog));
        QVERIFY(message(dialog).contains(u"port forwarding"_s));
        QCOMPARE(dialog.focusWidget(), edit(dialog, u"Port forwards:"_s));

        edit(dialog, u"Port forwards:"_s)->setText(u"tcp/8080:10.0.0.9:80"_s);
        QVERIFY(isAcceptable(dialog));
        QCOMPARE(message(dialog), QString());
    }

    // A new dialog does not complain about what was not entered yet.
    void complainsOnceFieldIsLeft()
    {
        NetworkDialog dialog(NetworkDialog::Mode::Add, {}, {lab()});
        dialog.show();
        dialog.activateWindow();
        QLineEdit *name = edit(dialog, u"Name:"_s);
        QLineEdit *gateway = edit(dialog, u"Gateway:"_s);
        name->setFocus();
        QTRY_VERIFY(name->hasFocus());
        QVERIFY(!isAcceptable(dialog));
        QCOMPARE(message(dialog), QString());

        // A name in use is one while typing already, but not its beginning.
        QTest::keyClicks(name, u"la"_s);
        QCOMPARE(message(dialog), QString());
        QTest::keyClicks(name, u"b"_s);
        QVERIFY(message(dialog).contains(u"already exists"_s));
        QTest::keyClicks(name, u"2"_s);
        QCOMPARE(message(dialog), QString());

        gateway->setFocus();
        QTest::keyClicks(gateway, u"10."_s);
        QCOMPARE(message(dialog), QString());
        name->setFocus();
        QVERIFY(message(dialog).contains(u"valid IPv4 gateway"_s));
    }

    void complainsAboutFieldLeftUntouched()
    {
        NetworkDialog dialog(NetworkDialog::Mode::Add, {}, {});
        dialog.show();
        dialog.activateWindow();
        edit(dialog, u"Name:"_s)->setFocus();
        QTRY_VERIFY(edit(dialog, u"Name:"_s)->hasFocus());
        QCOMPARE(message(dialog), QString());
        edit(dialog, u"Gateway:"_s)->setFocus();
        QVERIFY(message(dialog).contains(u"name is required"_s));
    }

    // Ticking the box makes room for entries; they are not wrong before they are finished.
    void waitsForFirstPortForward()
    {
        NetworkDialog dialog(NetworkDialog::Mode::Edit, lab(), {lab()});
        dialog.show();
        dialog.activateWindow();
        check(dialog, u"Enable port forwarding"_s)->click();
        QLineEdit *forwards = edit(dialog, u"Port forwards:"_s);
        forwards->setFocus();
        QTRY_VERIFY(forwards->hasFocus());
        QTest::keyClicks(forwards, u"tcp/80"_s);
        QVERIFY(!isAcceptable(dialog));
        QCOMPARE(message(dialog), QString());
        edit(dialog, u"Name:"_s)->setFocus();
        QVERIFY(message(dialog).contains(u"port forwarding"_s));

        // What is there when the box is ticked counts at once.
        check(dialog, u"Enable port forwarding"_s)->click();
        QCOMPARE(message(dialog), QString());
        check(dialog, u"Enable port forwarding"_s)->click();
        QVERIFY(message(dialog).contains(u"port forwarding"_s));
    }

    void canGoAwayWhileShown()
    {
        auto dialog = std::make_unique<NetworkDialog>(NetworkDialog::Mode::Add, VirtualNetwork{}, QList{lab()});
        dialog->show();
        dialog->activateWindow();
        QLineEdit *name = edit(*dialog, u"Name:"_s);
        name->setFocus();
        QTRY_VERIFY(name->hasFocus());
        QTest::keyClicks(name, u"lab"_s);
        dialog.reset();
    }
};

QTEST_MAIN(NetworkDialogTest)

#include "networkdialogtest.moc"
