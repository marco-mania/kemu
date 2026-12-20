/*
 * SPDX-FileCopyrightText: 2026 Marco Nelles <marco@maniatek.de>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QBuffer>
#include <QTest>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include "utils/xmltext.h"

using namespace Qt::StringLiterals;

class XmlTextTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void withoutForbidden_data();
    void withoutForbidden();
    void writerAndReaderKeepTheText_data();
    void writerAndReaderKeepTheText();
};

void XmlTextTest::withoutForbidden_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("expected");

    const QChar high(0xd83d);
    const QChar low(0xde00);
    const QString emoji = QString(high) + low;

    QTest::newRow("plain") << u"Debian 12 <test> & \"more\""_s << u"Debian 12 <test> & \"more\""_s;
    QTest::newRow("tab, line feed, carriage return") << u"a\tb\nc\r\nd"_s << u"a\tb\nc\r\nd"_s;
    QTest::newRow("form feed and escape") << u"form\u000cfeed \u001b[1mbold"_s << u"formfeed [1mbold"_s;
    QTest::newRow("other control characters") << (u"a"_s + QChar(0) + u"b\u0001c\u0008d\u000be\u000ef\u001fg"_s) << u"abcdefg"_s;
    QTest::newRow("delete and C1 controls") << u"a\u007fb\u0085c\u009fd"_s << u"a\u007fb\u0085c\u009fd"_s;
    QTest::newRow("end of the BMP") << u"a\ufffdb\ufffec\uffffd"_s << u"a\ufffdbcd"_s;
    QTest::newRow("noncharacter allowed by XML") << u"a\ufdd0b"_s << u"a\ufdd0b"_s;
    QTest::newRow("surrogate pair") << (u"a"_s + emoji + u"b"_s) << (u"a"_s + emoji + u"b"_s);
    QTest::newRow("lone high surrogate") << (u"a"_s + high + u"b"_s) << u"ab"_s;
    QTest::newRow("lone low surrogate") << (u"a"_s + low + u"b"_s) << u"ab"_s;
    QTest::newRow("high surrogate at the end") << (u"ab"_s + high) << u"ab"_s;
    QTest::newRow("pair in the wrong order") << (u"a"_s + low + high + u"b"_s) << u"ab"_s;
    QTest::newRow("only forbidden characters") << u"\u0001\u000c\u001b"_s << QString();
    QTest::newRow("empty") << QString() << QString();
}

void XmlTextTest::withoutForbidden()
{
    QFETCH(QString, text);
    QFETCH(QString, expected);
    QCOMPARE(XmlText::withoutForbidden(text), expected);
}

void XmlTextTest::writerAndReaderKeepTheText_data()
{
    withoutForbidden_data();
}

// What is left survives QXmlStreamWriter and QXmlStreamReader, as an
// attribute and as text, with no error on either side.
void XmlTextTest::writerAndReaderKeepTheText()
{
    QFETCH(QString, text);
    const QString cleaned = XmlText::withoutForbidden(text);

    QByteArray data;
    QBuffer out(&data);
    QVERIFY(out.open(QIODevice::WriteOnly));
    QXmlStreamWriter writer(&out);
    writer.writeStartDocument();
    writer.writeStartElement(u"Annotation"_s);
    writer.writeAttribute(u"text"_s, cleaned);
    writer.writeCharacters(cleaned);
    writer.writeEndElement();
    writer.writeEndDocument();
    QVERIFY(!writer.hasError());
    out.close();

    QXmlStreamReader reader(data);
    QString attribute;
    QString characters;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement())
            attribute = reader.attributes().value(u"text"_s).toString();
        else if (reader.isCharacters())
            characters += reader.text();
    }
    QVERIFY2(!reader.hasError(), qPrintable(reader.errorString()));
    QCOMPARE(attribute, cleaned);
    // Readers turn line ends in text into line feeds.
    QCOMPARE(characters, QString(cleaned).replace(u"\r\n"_s, u"\n"_s).replace(u'\r', u'\n'));
}

QTEST_GUILESS_MAIN(XmlTextTest)

#include "xmltexttest.moc"
