/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// DISPLAY_LAYOUT and GRAPHICS_INFO as KEMU reads them. The wire format both
// ends share is tested in agent/autotests/agentwireformattest.cpp.

#include <QCborArray>
#include <QTest>

#include "utils/kemuagentprotocol.h"

using namespace Qt::StringLiterals;
using namespace KemuAgentProtocol;

namespace
{
QCborMap output(const QString &name, uint head, const QRect &geometry, double scale = 1.0, const QString &transform = u"normal"_s)
{
    return QCborMap{
        {u"name"_s, name},
        {u"head"_s, head},
        {u"enabled"_s, true},
        {u"x"_s, geometry.x()},
        {u"y"_s, geometry.y()},
        {u"width"_s, geometry.width()},
        {u"height"_s, geometry.height()},
        {u"mode"_s, QCborMap{{u"width"_s, qRound(geometry.width() * scale)}, {u"height"_s, qRound(geometry.height() * scale)}, {u"refresh"_s, 60000}}},
        {u"scale"_s, scale},
        {u"transform"_s, transform},
    };
}

// The two monitors of appendix D.5.
QCborMap exampleLayout()
{
    QCborMap left = output(u"Virtual-1"_s, 0, QRect(0, 0, 1920, 1080));
    left.insert(u"primary"_s, true);
    return QCborMap{
        {u"generation"_s, 4},
        {u"source"_s, u"wayland"_s},
        {u"space"_s, QCborMap{{u"x"_s, 0}, {u"y"_s, 0}, {u"width"_s, 3200}, {u"height"_s, 1080}}},
        {u"outputs"_s, QCborArray{left, output(u"Virtual-2"_s, 1, QRect(1920, 0, 1280, 720), 2.0)}},
    };
}
} // namespace

class KemuAgentProtocolTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void parsesLayout()
    {
        const auto layout = parseLayout(exampleLayout());
        QVERIFY(layout);
        QCOMPARE(layout->generation, quint64(4));
        QCOMPARE(layout->space, QRect(0, 0, 3200, 1080));
        QCOMPARE(layout->source, u"wayland"_s);
        QCOMPARE(layout->outputs.size(), 2);
        const DisplayOutput &right = layout->outputs.at(1);
        QCOMPARE(right.name, u"Virtual-2"_s);
        QCOMPARE(right.head, std::optional<uint>(1));
        QCOMPARE(right.geometry, QRect(1920, 0, 1280, 720));
        QCOMPARE(right.modeSize, QSize(2560, 1440));
        QCOMPARE(right.refreshMilliHz, 60000);
        QCOMPARE(right.scale, 2.0);
        QVERIFY(layout->outputs.at(0).primary);
        QVERIFY(!right.primary);

        QCOMPARE(layout->outputForHead(1), &layout->outputs.at(1));
        QVERIFY(!layout->outputForHead(2));
    }

    void layoutOutputsWithoutHead()
    {
        QCborMap body = exampleLayout();
        QCborArray outputs = body.value(u"outputs"_s).toArray();
        QCborMap second = outputs.at(1).toMap();
        second.remove(u"head"_s);
        outputs[1] = second;
        QCborMap disabled{{u"name"_s, u"Virtual-3"_s}, {u"head"_s, 2}, {u"enabled"_s, false}};
        outputs.append(disabled);
        body.insert(u"outputs"_s, outputs);

        const auto layout = parseLayout(body);
        QVERIFY(layout);
        QCOMPARE(layout->outputs.size(), 3);
        QVERIFY(!layout->outputs.at(1).head);
        QVERIFY(!layout->outputForHead(1));
        // Disabled outputs need no geometry and never place the pointer.
        QVERIFY(!layout->outputs.at(2).enabled);
        QVERIFY(!layout->outputForHead(2));
    }

    void layoutUnknownValuesFallBack()
    {
        QCborMap body = exampleLayout();
        QCborArray outputs = body.value(u"outputs"_s).toArray();
        QCborMap first = outputs.at(0).toMap();
        first.insert(u"transform"_s, u"sideways"_s);
        first.insert(u"scale"_s, -1.0);
        first.insert(u"future"_s, QCborMap{{u"field"_s, 1}});
        outputs[0] = first;
        body.insert(u"outputs"_s, outputs);
        body.insert(u"future"_s, u"ignored"_s);

        const auto layout = parseLayout(body);
        QVERIFY(layout);
        QCOMPARE(layout->outputs.at(0).transform, u"normal"_s);
        QCOMPARE(layout->outputs.at(0).scale, 1.0);
    }

    void layoutRejected_data()
    {
        QTest::addColumn<QCborMap>("body");

        QCborMap body = exampleLayout();
        body.remove(u"generation"_s);
        QTest::newRow("no generation") << body;

        body = exampleLayout();
        body.insert(u"space"_s, QCborMap{{u"x"_s, 0}, {u"y"_s, 0}, {u"width"_s, MaxCoordinate + 1}, {u"height"_s, 1080}});
        QTest::newRow("space too wide") << body;

        body = exampleLayout();
        body.insert(u"outputs"_s, u"none"_s);
        QTest::newRow("outputs not a list") << body;

        body = exampleLayout();
        QCborArray many;
        for (int i = 0; i <= MaxOutputs; ++i)
            many.append(output(u"Virtual-%1"_s.arg(i), uint(i), QRect(i * 100, 0, 100, 100)));
        body.insert(u"outputs"_s, many);
        QTest::newRow("too many outputs") << body;

        body = exampleLayout();
        QCborArray outputs = body.value(u"outputs"_s).toArray();
        QCborMap first = outputs.at(0).toMap();
        first.remove(u"width"_s);
        outputs[0] = first;
        body.insert(u"outputs"_s, outputs);
        QTest::newRow("enabled without geometry") << body;

        body = exampleLayout();
        outputs = body.value(u"outputs"_s).toArray();
        first = outputs.at(0).toMap();
        first.insert(u"x"_s, -MaxCoordinate - 1);
        outputs[0] = first;
        body.insert(u"outputs"_s, outputs);
        QTest::newRow("coordinate out of range") << body;

        body = exampleLayout();
        outputs = body.value(u"outputs"_s).toArray();
        outputs.append(u"Virtual-9"_s);
        body.insert(u"outputs"_s, outputs);
        QTest::newRow("output not a map") << body;
    }

    void layoutRejected()
    {
        QFETCH(QCborMap, body);
        QVERIFY(!parseLayout(body));
    }

    void parsesGraphicsInfo()
    {
        const QCborMap body{{u"capsets"_s, QCborArray{1, 2, 4, 6}},
                            {u"gl"_s,
                             QCborMap{{u"renderer"_s, u"Mesa Intel(R) Graphics (ADL GT2)"_s},
                                      {u"vendor"_s, u"Intel"_s},
                                      {u"version"_s, u"4.6 (Compatibility Profile) Mesa 26.1.0"_s},
                                      {u"future"_s, true}}},
                            {u"future"_s, 1}};
        const auto graphics = parseGraphicsInfo(body);
        QVERIFY(graphics);
        QCOMPARE(graphics->capsets, std::optional(QList<uint>{1, 2, 4, 6}));
        QVERIFY(graphics->hasCapset(Capset::Drm));
        QVERIFY(!graphics->hasCapset(3));
        QCOMPARE(graphics->glRenderer, u"Mesa Intel(R) Graphics (ADL GT2)"_s);
        QCOMPARE(graphics->glVendor, u"Intel"_s);

        // Everything is optional; unknown and empty differ.
        const auto empty = parseGraphicsInfo(QCborMap());
        QVERIFY(empty);
        QVERIFY(!empty->capsets);
        QVERIFY(!empty->hasCapset(Capset::Virgl));
        QVERIFY(empty->glRenderer.isEmpty());
        const auto none = parseGraphicsInfo(QCborMap{{u"capsets"_s, QCborArray()}, {u"gl"_s, QCborValue(nullptr)}});
        QVERIFY(none);
        QCOMPARE(none->capsets, std::optional(QList<uint>()));
    }

    void graphicsInfoRejected_data()
    {
        QTest::addColumn<QCborMap>("body");
        QTest::newRow("capsets-not-array") << QCborMap{{u"capsets"_s, 6}};
        QTest::newRow("capset-text") << QCborMap{{u"capsets"_s, QCborArray{u"drm"_s}}};
        QTest::newRow("capset-too-large") << QCborMap{{u"capsets"_s, QCborArray{64}}};
        QCborArray many;
        for (int i = 0; i <= MaxCapsets; ++i)
            many.append(1);
        QTest::newRow("too-many-capsets") << QCborMap{{u"capsets"_s, many}};
        QTest::newRow("gl-not-map") << QCborMap{{u"gl"_s, u"virgl"_s}};
        QTest::newRow("gl-without-renderer") << QCborMap{{u"gl"_s, QCborMap{{u"vendor"_s, u"Mesa"_s}}}};
        QTest::newRow("gl-empty-renderer") << QCborMap{{u"gl"_s, QCborMap{{u"renderer"_s, QString()}}}};
        QTest::newRow("gl-long-renderer") << QCborMap{{u"gl"_s, QCborMap{{u"renderer"_s, QString(256, u'x')}}}};
    }

    void graphicsInfoRejected()
    {
        QFETCH(QCborMap, body);
        QVERIFY(!parseGraphicsInfo(body));
    }
};

QTEST_GUILESS_MAIN(KemuAgentProtocolTest)
#include "kemuagentprotocoltest.moc"
