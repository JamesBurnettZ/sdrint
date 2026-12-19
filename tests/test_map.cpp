// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "map/basemap.h"
#include "map/coords.h"

#include <QtTest>

using namespace sdrint::map;

class TestMap : public QObject {
    Q_OBJECT
private slots:
    void parseFormats_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<double>("lat");
        QTest::addColumn<double>("lon");
        const double lat = 38.8895, lon = -77.0353;
        QTest::newRow("decimal comma") << "38.8895, -77.0353" << lat << lon;
        QTest::newRow("decimal space") << "38.8895 -77.0353" << lat << lon;
        QTest::newRow("plus sign") << "+38.8895,-77.0353" << lat << lon;
        QTest::newRow("suffix hemi") << "38.8895N 77.0353W" << lat << lon;
        QTest::newRow("prefix hemi") << "N38.8895 W77.0353" << lat << lon;
        QTest::newRow("lon first") << "77.0353W 38.8895N" << lat << lon;
        QTest::newRow("degree sign") << QString::fromUtf8("38.8895° N, 77.0353° W") << lat << lon;
        QTest::newRow("labels") << "lat: 38.8895 lon: -77.0353" << lat << lon;
        QTest::newRow("DM") << "38 53.37 N, 77 02.118 W" << 38 + 53.37 / 60 << -(77 + 2.118 / 60);
        QTest::newRow("DM prefix") << QString::fromUtf8("N38°53.37' W077°02.118'") << 38 + 53.37 / 60
                                   << -(77 + 2.118 / 60);
        QTest::newRow("DMS") << QString::fromUtf8("38°53'22.2\"N 77°2'7.1\"W") << 38 + 53 / 60.0 + 22.2 / 3600
                             << -(77 + 2 / 60.0 + 7.1 / 3600);
        QTest::newRow("DMS no hemi") << "38 53 22.2, -77 2 7.1" << 38 + 53 / 60.0 + 22.2 / 3600
                                     << -(77 + 2 / 60.0 + 7.1 / 3600);
        QTest::newRow("APRS") << "3853.37N/07702.12W" << 38 + 53.37 / 60 << -(77 + 2.12 / 60);
        QTest::newRow("southern/eastern") << "33.8688 S, 151.2093 E" << -33.8688 << 151.2093;
    }
    void parseFormats()
    {
        QFETCH(QString, text);
        QFETCH(double, lat);
        QFETCH(double, lon);
        const auto p = parseCoordinates(text);
        QVERIFY2(p.has_value(), qPrintable(text));
        QVERIFY2(qAbs(p->lat - lat) < 1e-6 && qAbs(p->lon - lon) < 1e-6,
                 qPrintable(QStringLiteral("%1 -> %2, %3").arg(text).arg(p->lat, 0, 'f', 6).arg(p->lon, 0, 'f', 6)));
    }

    void rejects()
    {
        for (const char* bad : {"", "hello", "38.8", "95, 10", "10, 190", "38 61 N 77 2 W", "38N 77N", "-38N 77W",
                                "1 2 3"})
            QVERIFY2(!parseCoordinates(QString::fromLatin1(bad)), bad);
    }

    void maidenheadGrid()
    {
        QCOMPARE(maidenhead(38.8895, -77.0353), QStringLiteral("FM18lv"));
        QCOMPARE(maidenhead(38.8895, -77.0353, 2), QStringLiteral("FM18"));
        const auto c = fromMaidenhead(QStringLiteral("FM18lv"));
        QVERIFY(c);
        QCOMPARE(maidenhead(c->lat, c->lon), QStringLiteral("FM18lv"));
        const auto p = parseCoordinates(QStringLiteral("fm18LV"));
        QVERIFY(p);
        QVERIFY(qAbs(p->lat - 38.8958) < 0.03 && qAbs(p->lon + 77.0417) < 0.05);
    }

    void formatting()
    {
        QCOMPARE(formatDecimal(38.8895, -77.0353), QStringLiteral("38.88950, -77.03530"));
        QCOMPARE(formatDms(38.8895, -77.0353), QString::fromUtf8("38°53'22.2\"N 077°02'07.1\"W"));
        const auto back = parseCoordinates(formatDms(-33.8688, 151.2093));
        QVERIFY(back && qAbs(back->lat + 33.8688) < 1e-4 && qAbs(back->lon - 151.2093) < 1e-4);
    }

    void mercator()
    {
        QCOMPARE(mercatorY(0), 0.0);
        QVERIFY(qAbs(mercatorY(kMaxMercatorLat) - 180.0) < 1e-6);
        for (double lat : {-80.0, -33.3, 0.5, 38.8895, 60.0, 85.0})
            QVERIFY(qAbs(latitudeFromMercatorY(mercatorY(lat)) - lat) < 1e-9);
    }

    void builtinBaseMap()
    {
        const BaseMap& m = BaseMap::builtin();
        QVERIFY(!m.isEmpty());
        for (const char* name : {"land", "lakes", "borders", "states", "highways", "usroutes", "interstates", "places", "towns"})
            QVERIFY2(m.layer(QString::fromLatin1(name)), name);
        // the Capital Beltway (I-495) and I-95 pass close to Washington, DC
        const QPointF dc(-77.0353, mercatorY(38.8895));
        const QRectF box(dc.x() - 0.2, dc.y() - 0.2, 0.4, 0.4);
        QStringList near;
        for (const MapFeature& f : m.layer(QStringLiteral("interstates"))->features)
            if (f.bounds.intersects(box))
                near << f.label;
        QVERIFY2(near.contains(QStringLiteral("I-495")) || near.contains(QStringLiteral("I-95")),
                 qPrintable(near.join(QLatin1Char(' '))));
        bool washington = false;
        for (const MapFeature& f : m.layer(QStringLiteral("places"))->features)
            washington |= f.label.startsWith(QStringLiteral("Washington")) && box.contains(f.point);
        QVERIFY(washington);
        // GeoNames towns: hundreds of thousands, small places included, biggest first
        const MapLayer* towns = m.layer(QStringLiteral("towns"));
        QVERIFY(towns && towns->features.size() > 100000);
        QVERIFY(towns->features.first().minZoom <= towns->features.last().minZoom);
        bool fortHunt = false;
        for (const MapFeature& f : towns->features)
            fortHunt |= f.label == QLatin1String("Fort Hunt") && qAbs(f.point.x() + 77.06) < 0.05;
        QVERIFY(fortHunt);
        BaseMap bad;
        QVERIFY(!bad.load(QByteArray("SDRMAP02\x05\x00\x00\x00", 12)));
        QVERIFY(!bad.load(QByteArray("nope")));
    }
};

QTEST_GUILESS_MAIN(TestMap)
#include "test_map.moc"
