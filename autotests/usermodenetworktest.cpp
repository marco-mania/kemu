/*
 * SPDX-FileCopyrightText: 2027 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUdpSocket>

#include "utils/usermodenetwork.h"

using namespace Qt::StringLiterals;

class UserModeNetworkTest : public QObject
{
    Q_OBJECT

private:
    using Protocol = PortForwardRule::Protocol;

    static quint16 freeTcpPort()
    {
        QTcpServer server;
        server.listen(QHostAddress::LocalHost);
        return server.serverPort();
    }

private Q_SLOTS:
    void forwardsPorts()
    {
        const quint16 port = freeTcpPort();
        UserModeNetwork network;
        const QSignalSpy failed(&network, &UserModeNetwork::portForwardsFailed);
        QVERIFY(network.start({{Protocol::Tcp, port, 80}}));

        QTcpSocket socket;
        const auto connects = [&] {
            socket.connectToHost(QHostAddress::LocalHost, port);
            return socket.waitForConnected(200);
        };
        QTRY_VERIFY(connects());
        QCOMPARE(failed.count(), 0);

        network.stop();
        socket.abort();
        QVERIFY(!connects());
    }

    // The network works without the ports it cannot have, and says which.
    void reportsBusyPorts()
    {
        QTcpServer tcp;
        QVERIFY(tcp.listen(QHostAddress::LocalHost));
        QUdpSocket udp;
        QVERIFY(udp.bind(QHostAddress::LocalHost, 0, QAbstractSocket::DontShareAddress));
        const quint16 port = freeTcpPort();

        UserModeNetwork network;
        const QSignalSpy failed(&network, &UserModeNetwork::portForwardsFailed);
        QVERIFY(network.start({{Protocol::Tcp, tcp.serverPort(), 80}, {Protocol::Tcp, port, 22}, {Protocol::Udp, udp.localPort(), 53}}));
        QTRY_COMPARE(failed.count(), 1);
        const QStringList ports = failed.first().first().toStringList();
        QCOMPARE(ports.size(), 2);
        QVERIFY(ports.at(0).startsWith(u"TCP %1: "_s.arg(tcp.serverPort())));
        QVERIFY(ports.at(1).startsWith(u"UDP %1: "_s.arg(udp.localPort())));
        QVERIFY(network.isRunning());

        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(socket.waitForConnected(2000));
    }

    void reportsPortOfAnotherNetwork_data()
    {
        QTest::addColumn<PortForwardRule::Protocol>("protocol");
        QTest::newRow("TCP") << Protocol::Tcp;
        QTest::newRow("UDP") << Protocol::Udp;
    }

    void reportsPortOfAnotherNetwork()
    {
        QFETCH(const PortForwardRule::Protocol, protocol);
        const QList<PortForwardRule> rules{{protocol, freeTcpPort(), 80}};
        UserModeNetwork first;
        UserModeNetwork second;
        const QSignalSpy firstFailed(&first, &UserModeNetwork::portForwardsFailed);
        QSignalSpy secondFailed(&second, &UserModeNetwork::portForwardsFailed);
        QVERIFY(first.start(rules));
        QTest::qWait(200);
        QVERIFY(second.start(rules));
        QVERIFY(secondFailed.wait());
        QCOMPARE(firstFailed.count(), 0);
    }
};

QTEST_GUILESS_MAIN(UserModeNetworkTest)

#include "usermodenetworktest.moc"
