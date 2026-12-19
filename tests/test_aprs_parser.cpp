// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "aprs/aprs_parser.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::aprs;

namespace {
Packet tnc2(const char* line)
{
    auto p = parseTnc2(QByteArray(line));
    if (!p)
        qFatal("bad tnc2 line %s", line);
    return *p;
}
} // namespace

class TestAprsParser : public QObject {
    Q_OBJECT
private slots:
    void plainPosition()
    {
        Packet p = tnc2("N0CALL-9>APRS,WIDE1-1,WIDE2-1:!4903.50N/07201.75W-Test 001234");
        QCOMPARE(p.type, PacketType::Position);
        QCOMPARE(p.source, QStringLiteral("N0CALL-9"));
        QCOMPARE(p.path.size(), 2);
        QVERIFY(qAbs(*p.lat - 49.058333) < 1e-5);
        QVERIFY(qAbs(*p.lon - -72.029167) < 1e-5);
        QCOMPARE(p.symbolTable, QLatin1Char('/'));
        QCOMPARE(p.symbolCode, QLatin1Char('-'));
        QCOMPARE(p.comment, QStringLiteral("Test 001234"));
        QVERIFY(!p.compressed);
    }

    void positionWithCourseSpeedAltitudeAndTimestamp()
    {
        Packet p = tnc2("K1ABC>APRS:@092345z4903.50N/07201.75W>088/036/A=001234 mobile");
        QCOMPARE(p.type, PacketType::Position);
        QVERIFY(p.messaging);
        QCOMPARE(p.timestamp, QStringLiteral("092345z"));
        QCOMPARE(*p.courseDeg, 88.0);
        QCOMPARE(*p.speedKnots, 36.0);
        QCOMPARE(*p.altitudeFt, 1234.0);
        QCOMPARE(p.comment, QStringLiteral("mobile"));
        const Event e = toEvent(p, 1000, 144.39);
        QCOMPARE(e.sourceId, QStringLiteral("K1ABC"));
        QVERIFY(qAbs(*e.speedKmh - 66.672) < 1e-3);
        QVERIFY(qAbs(*e.altitudeM - 376.1232) < 1e-3);
        QCOMPARE(*e.headingDeg, 88.0);
    }

    void ambiguousPosition()
    {
        Packet p = tnc2("K1ABC>APRS:!4903.  N/07201.  W-");
        QCOMPARE(p.type, PacketType::Position);
        QCOMPARE(p.ambiguity, 2);
        QVERIFY(qAbs(*p.lat - 49.05) < 1e-6);
    }

    void compressedPosition()
    {
        Packet p = tnc2("K1ABC>APRS:=/5L!!<*e7>7P[");
        QCOMPARE(p.type, PacketType::Position);
        QVERIFY(p.compressed);
        QVERIFY(qAbs(*p.lat - 49.5) < 1e-4);
        QVERIFY(qAbs(*p.lon - -72.75) < 1e-4);
        QCOMPARE(p.symbolCode, QLatin1Char('>'));
        QCOMPARE(*p.courseDeg, 88.0);
        QVERIFY(qAbs(*p.speedKnots - 36.2) < 0.1);
    }

    void compressedAltitude()
    {
        Packet p = tnc2("K1ABC>APRS:!/5L!!<*e7OS]S");
        QVERIFY(p.compressed);
        QVERIFY(qAbs(*p.altitudeFt - 10004) < 1.0);
        QVERIFY(!p.courseDeg.has_value());
    }

    void micE()
    {
        // Destination S32U6T: 33 25.64 N, message bits 100 (Returning),
        // no longitude offset, West. Info: 72 07.74 W, 125 kn, course 45,
        // symbol '>' on the primary table, altitude 61 m.
        Packet p = tnc2("N0CALL-7>S32U6T,WIDE1-1:`d#f(NI>/\"4T}Hello");
        QCOMPARE(p.type, PacketType::MicE);
        QVERIFY2(qAbs(*p.lat - (33 + 25.64 / 60.0)) < 1e-5, qPrintable(QString::number(*p.lat)));
        QVERIFY2(qAbs(*p.lon - -(72 + 7.74 / 60.0)) < 1e-5, qPrintable(QString::number(*p.lon)));
        QCOMPARE(*p.speedKnots, 125.0);
        QCOMPARE(*p.courseDeg, 45.0);
        QCOMPARE(p.symbolCode, QLatin1Char('>'));
        QCOMPARE(p.symbolTable, QLatin1Char('/'));
        QCOMPARE(p.micEMessage, QStringLiteral("Returning"));
        QVERIFY(qAbs(*p.altitudeFt * 0.3048 - 61.0) < 1e-6);
        QCOMPARE(p.comment, QStringLiteral("Hello"));
    }

    void micESouthEastOffset()
    {
        // 'L'... digits only: dest "3416LY" -> lat 34 16.?? ; use a clean one:
        // "T5RQZY": T=4 (std 1), 5 (0), R=2 (1), Q=1 South? Q is P-Z -> North.
        // Build: lat 45 12.34 S, lon 150 30.00 E -> dest "4512 34" with
        // char4 digit (South), char5 offset (P-Z), char6 digit (East).
        // digits 4 5 1 2 3 4 -> "451" + '2' (S) + 'S'(=3, offset) + '4' (E)
        Packet p = tnc2("VK2XYZ>4512S4:`F7B(NI-/");
        // lon: 150 -> 150-100=50 +28 = 78 'N'? we use 'F' (70): 70-28=42+100=142
        QCOMPARE(p.type, PacketType::MicE);
        QVERIFY(qAbs(*p.lat - -(45 + 12.34 / 60.0)) < 1e-5);
        QVERIFY(qAbs(*p.lon - (142 + (('7' - 28) + ('B' - 28) / 100.0) / 60.0)) < 1e-5);
        QCOMPARE(p.micEMessage, QStringLiteral("Emergency"));
    }

    void weatherPosition()
    {
        Packet p = tnc2("WX1ABC>APRS:=4903.50N/07201.75W_220/004g005t077r000p000P000h50b09900wRSW");
        QCOMPARE(p.type, PacketType::Position);
        QVERIFY(p.hasPosition());
        QCOMPARE(p.weather.value(QStringLiteral("wind_dir_deg")), 220.0);
        QCOMPARE(p.weather.value(QStringLiteral("wind_speed_mph")), 4.0);
        QCOMPARE(p.weather.value(QStringLiteral("wind_gust_mph")), 5.0);
        QCOMPARE(p.weather.value(QStringLiteral("temp_f")), 77.0);
        QCOMPARE(p.weather.value(QStringLiteral("humidity_pct")), 50.0);
        QCOMPARE(p.weather.value(QStringLiteral("pressure_mbar")), 990.0);
        QVERIFY(p.summary().startsWith(QStringLiteral("Weather")));
        const Event e = toEvent(p, 0, 144.39);
        QVERIFY(!e.speedKmh.has_value());   // wind is not the station's speed
    }

    void positionlessWeather()
    {
        Packet p = tnc2("WX1ABC>APRS:_10090556c220s004g005t-05r000p000P000h00b10132");
        QCOMPARE(p.type, PacketType::Weather);
        QCOMPARE(p.timestamp, QStringLiteral("10090556"));
        QCOMPARE(p.weather.value(QStringLiteral("temp_f")), -5.0);
        QCOMPARE(p.weather.value(QStringLiteral("humidity_pct")), 100.0);
        QVERIFY(qAbs(p.weather.value(QStringLiteral("pressure_mbar")) - 1013.2) < 1e-9);
        QVERIFY(!p.hasPosition());
    }

    void message()
    {
        Packet p = tnc2("KB2ICI-14>APRS::WU2Z     :Testing{003");
        QCOMPARE(p.type, PacketType::Message);
        QCOMPARE(p.addressee, QStringLiteral("WU2Z"));
        QCOMPARE(p.messageText, QStringLiteral("Testing"));
        QCOMPARE(p.messageId, QStringLiteral("003"));
        QCOMPARE(p.summary(), QStringLiteral("Message to WU2Z: Testing"));

        Packet a = tnc2("WU2Z>APRS::KB2ICI-14:ack003");
        QVERIFY(a.isAck);
        QCOMPARE(a.messageId, QStringLiteral("003"));
        QVERIFY(!a.hasPosition());
        const Event e = toEvent(a, 0, 144.39);
        QVERIFY(!e.hasPosition());   // stored without a position
    }

    void object()
    {
        Packet p = tnc2("N0CALL>APRS:;LEADER   *092345z4903.50N/07201.75W>088/036");
        QCOMPARE(p.type, PacketType::Object);
        QCOMPARE(p.objectName, QStringLiteral("LEADER"));
        QVERIFY(p.alive);
        QCOMPARE(p.timestamp, QStringLiteral("092345z"));
        QVERIFY(qAbs(*p.lat - 49.058333) < 1e-5);
        QCOMPARE(*p.courseDeg, 88.0);
        const Event e = toEvent(p, 0, 144.39);
        QCOMPARE(e.sourceId, QStringLiteral("LEADER"));
        QCOMPARE(e.payload.value(QStringLiteral("from")).toString(), QStringLiteral("N0CALL"));

        Packet k = tnc2("N0CALL>APRS:;LEADER   _092345z4903.50N/07201.75W>");
        QVERIFY(!k.alive);
        QVERIFY(k.summary().contains(QStringLiteral("killed")));
    }

    void compressedObject()
    {
        Packet p = tnc2("N0CALL>APRS:;HOSPITAL *111111z/5L!!<*e7h   ER");
        QCOMPARE(p.type, PacketType::Object);
        QVERIFY(p.compressed);
        QVERIFY(qAbs(*p.lat - 49.5) < 1e-4);
        QCOMPARE(p.symbolCode, QLatin1Char('h'));
    }

    void item()
    {
        Packet p = tnc2("N0CALL>APRS:)AID #2!4903.50N/07201.75WA");
        QCOMPARE(p.type, PacketType::Item);
        QCOMPARE(p.objectName, QStringLiteral("AID #2"));
        QVERIFY(p.alive);
        QVERIFY(p.hasPosition());
    }

    void status()
    {
        Packet p = tnc2("N0CALL>APRS:>092345zNet Control Center");
        QCOMPARE(p.type, PacketType::Status);
        QCOMPARE(p.status, QStringLiteral("Net Control Center"));
        QCOMPARE(p.timestamp, QStringLiteral("092345z"));
        Packet q = tnc2("N0CALL>APRS:>On the air");
        QCOMPARE(q.status, QStringLiteral("On the air"));
    }

    void telemetry()
    {
        Packet p = tnc2("N0CALL>APRS:T#005,199,000,255,073,123,01101001");
        QCOMPARE(p.type, PacketType::Telemetry);
        QCOMPARE(p.telemetrySeq, 5);
        QCOMPARE(p.telemetryAnalog.size(), 5);
        QCOMPARE(p.telemetryAnalog[3], 73.0);
        QCOMPARE(p.telemetryBits, QStringLiteral("01101001"));
    }

    void thirdParty()
    {
        Packet p = tnc2("N0CALL>APRS:}KB2ICI>APRS,TCPIP,N0CALL*:!4903.50N/07201.75W-inner");
        QCOMPARE(p.type, PacketType::Position);
        QCOMPARE(p.source, QStringLiteral("KB2ICI"));
        QCOMPARE(p.comment, QStringLiteral("inner"));
    }

    void positionLaterInField()
    {
        Packet p = tnc2("N0CALL>APRS:TheNet X1J4 (BFLD)!4903.50N/07201.75Wn");
        QCOMPARE(p.type, PacketType::Position);
        QVERIFY(p.hasPosition());
    }

    void unknownStillStored()
    {
        Packet p = tnc2("N0CALL>APRS:<IGATE,MSG_CNT=1");
        QCOMPARE(p.type, PacketType::Other);
        const Event e = toEvent(p, 5, 144.39);
        QCOMPARE(e.sourceId, QStringLiteral("N0CALL"));
        QVERIFY(!e.summary.isEmpty());
        QVERIFY(!e.hasPosition());
    }

    void garbageDoesNotCrash()
    {
        const char* bad[] = {"A>B:!", "A>B:!49", "A>B:=/5L", "A>B:;SHORT", "A>B:`", "A>B:)", "A>B::x",
                             "A>B:T#", "A>B:_", "A>B:}", "A>B:@1234"};
        for (const char* b : bad) {
            Packet p = tnc2(b);
            QVERIFY(!p.summary().isNull());
            toEvent(p, 0, 0);
        }
    }
};

QTEST_GUILESS_MAIN(TestAprsParser)
#include "test_aprs_parser.moc"
