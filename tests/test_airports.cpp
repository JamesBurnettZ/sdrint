// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "services/airports.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace sdrint::services;

class TestAirports : public QObject {
    Q_OBJECT
private slots:
    void csvQuotesCommasAndLineBreaks()
    {
        const QByteArray csv = "a,b,c\r\n"
                               "1,\"x, y\",\"say \"\"hi\"\"\"\r\n"
                               "2,\"two\nlines\",\n"
                               "3,,last";
        const QList<QStringList> rows = parseCsv(csv);
        QCOMPARE(rows.size(), 4);
        QCOMPARE(rows[1], (QStringList{"1", "x, y", "say \"hi\""}));
        QCOMPARE(rows[2], (QStringList{"2", "two\nlines", ""}));
        QCOMPARE(rows[3], (QStringList{"3", "", "last"}));
    }

    void militaryNames()
    {
        for (const char* n : {"Joint Base Andrews", "Langley Air Force Base", "Patuxent River Naval Air Station",
                              "Davison Army Air Field", "Quantico Marine Corps Airfield / Turner Field", "Ramstein Air Base",
                              "RAF Lakenheath", "Barksdale AFB"})
            QVERIFY2(looksMilitary(QString::fromUtf8(n), {}), n);
        for (const char* n : {"Washington Dulles International Airport", "Nashville International Airport",
                              "Raffles Field", "Baltimore/Washington International Thurgood Marshall Airport"})
            QVERIFY2(!looksMilitary(QString::fromUtf8(n), {}), n);
        QVERIFY(looksMilitary(QStringLiteral("Some Field"), QStringLiteral("USAF, former")));
    }

    void buildKeepsTheRightFields()
    {
        const QByteArray airports =
            "\"id\",\"ident\",\"type\",\"name\",\"latitude_deg\",\"longitude_deg\",\"elevation_ft\",\"icao_code\",\"iata_code\",\"gps_code\",\"keywords\"\n"
            "1,\"KBIG\",\"large_airport\",\"Big International Airport\",38.9,-77.4,300,\"KBIG\",\"BIG\",\"KBIG\",\n"
            "2,\"KMED\",\"medium_airport\",\"Middle Regional Airport\",38.5,-77.0,50,,\"\",\"KMED\",\n"
            "3,\"KSML\",\"small_airport\",\"Tiny Field\",38.1,-77.1,20,,,,\n"
            "4,\"KMIL\",\"small_airport\",\"Testing Army Air Field\",38.2,-77.2,10,,,\"KMIL\",\n"
            "5,\"KSHT\",\"small_airport\",\"Short Air Force Base\",38.3,-77.3,10,,,,\n"
            "6,\"KHEL\",\"heliport\",\"Navy Heliport\",38.4,-77.4,10,,,,\n";
        const QByteArray runways =
            "\"id\",\"airport_ident\",\"length_ft\",\"width_ft\",\"closed\",\"le_latitude_deg\",\"le_longitude_deg\",\"he_latitude_deg\",\"he_longitude_deg\"\n"
            "1,\"KBIG\",11500,150,0,38.91,-77.41,38.93,-77.39\n"
            "2,\"KBIG\",9000,150,1,38.92,-77.42,38.94,-77.40\n"   // closed: left out
            "3,\"KMIL\",5000,100,0,,,,\n"                          // no geometry, but counts as a runway
            "4,\"KSHT\",800,60,0,38.3,-77.3,38.31,-77.3\n";        // too short for a military base
        AirportsData d;
        QString err;
        QVERIFY2(buildAirports(airports, runways, QStringLiteral("2026-11-20"), &d, &err), qPrintable(err));
        QCOMPARE(d.total, 3);
        QCOMPARE(d.large, 1);
        QCOMPARE(d.medium, 1);
        QCOMPARE(d.military, 1);
        const QJsonObject doc = QJsonDocument::fromJson(d.json).object();
        QCOMPARE(doc.value("generated").toString(), QStringLiteral("2026-11-20"));
        const QJsonArray list = doc.value("airports").toArray();
        QCOMPARE(list.size(), 3);
        const QJsonArray big = list[0].toArray();   // large first
        QCOMPARE(big[0].toString(), QStringLiteral("KBIG"));
        QCOMPARE(big[1].toString(), QStringLiteral("BIG"));
        QCOMPARE(big[8].toArray().size(), 1);        // the closed runway is gone
        QCOMPARE(list[1].toArray()[0].toString(), QStringLiteral("KMED"));   // code from gps_code
        const QJsonArray mil = list[2].toArray();
        QCOMPARE(mil[0].toString(), QStringLiteral("KMIL"));
        QCOMPARE(mil[6].toInt(), 1);
        QCOMPARE(mil[5].toInt(), 2);
    }

    void storeFallsBackToBuiltinAndKeepsBadFiles()
    {
        QTemporaryDir dir;
        const QString saved = dir.filePath("airports.json");
        {
            AirportsStore s(saved);   // nothing saved: the built-in copy
            QCOMPARE(s.info().value("source").toString(), QStringLiteral("built-in"));
            QVERIFY(s.info().value("total").toInt() > 2000);
            QVERIFY(s.info().value("military").toInt() > 200);
        }
        QFile f(saved);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"v\":1,\"airports\":[]}");   // too small to be real
        f.close();
        {
            AirportsStore s(saved);
            QCOMPARE(s.info().value("source").toString(), QStringLiteral("built-in"));
        }
        QVERIFY(QFile::exists(saved));   // never deleted, even when it is not used
    }
};

QTEST_GUILESS_MAIN(TestAirports)
#include "test_airports.moc"
