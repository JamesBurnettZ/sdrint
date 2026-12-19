// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/aircraft_tracker.h"
#include "adsb/category.h"
#include "adsb/cpr.h"
#include "adsb/military.h"
#include "adsb/modes.h"
#include "core/geo.h"

#include <QtTest>
#include <cstring>

using namespace sdrint;
using namespace sdrint::adsb;

class TestModeS : public QObject {
    Q_OBJECT
private slots:
    void crc24KnownFrames()
    {
        const char* frames[] = {"8D4840D6202CC371C32CE0576098", "8D40621D58C382D690C8AC2863A7",
                                "8D40621D58C386435CC412692AD6", "8D485020994409940838175B284F"};
        for (const char* f : frames) {
            const QByteArray b = QByteArray::fromHex(f);
            QCOMPARE(syndrome(reinterpret_cast<const uint8_t*>(b.constData()), 112), 0u);
        }
        // a corrupted frame has a non-zero syndrome
        QByteArray b = QByteArray::fromHex("8D4840D6202CC371C32CE0576099");
        QVERIFY(syndrome(reinterpret_cast<const uint8_t*>(b.constData()), 112) != 0);
    }

    void identification()
    {
        Decoder d;
        auto m = d.decodeHex(QStringLiteral("8D4840D6202CC371C32CE0576098"), 0);
        QVERIFY(m);
        QCOMPARE(m->df, 17);
        QCOMPARE(m->icaoHex(), QStringLiteral("4840D6"));
        QCOMPARE(m->typeCode, 4);
        QCOMPARE(m->callsign, QStringLiteral("KLM1023"));
    }

    void globalCpr()
    {
        Decoder d;
        auto even = d.decodeHex(QStringLiteral("8D40621D58C382D690C8AC2863A7"), 0);
        auto odd = d.decodeHex(QStringLiteral("8D40621D58C386435CC412692AD6"), 0);
        QVERIFY(even && odd);
        QVERIFY(!even->cpr->odd);
        QVERIFY(odd->cpr->odd);
        QCOMPARE(*even->altitudeFt, 38000);
        // The reference result (52.2572 N, 3.9194 E) uses the even frame as
        // the most recent one.
        auto pos = cpr::decodeGlobal(even->cpr->lat, even->cpr->lon, odd->cpr->lat, odd->cpr->lon, false);
        QVERIFY(pos);
        QVERIFY2(qAbs(pos->lat - 52.2572) < 1e-4, qPrintable(QString::number(pos->lat, 'f', 6)));
        QVERIFY2(qAbs(pos->lon - 3.9194) < 1e-4, qPrintable(QString::number(pos->lon, 'f', 6)));
        // With the odd frame as the most recent one the decoder returns the odd
        // frame's own position (52.2658 N, 3.9389 E): the aircraft moved about
        // 1.6 km between the two real-world frames.
        auto pos2 = cpr::decodeGlobal(even->cpr->lat, even->cpr->lon, odd->cpr->lat, odd->cpr->lon, true);
        QVERIFY(pos2);
        QVERIFY2(qAbs(pos2->lat - 52.2658) < 1e-4, qPrintable(QString::number(pos2->lat, 'f', 6)));
        QVERIFY2(qAbs(pos2->lon - 3.9389) < 1e-4, qPrintable(QString::number(pos2->lon, 'f', 6)));
    }

    void localCpr()
    {
        Decoder d;
        auto even = d.decodeHex(QStringLiteral("8D40621D58C382D690C8AC2863A7"), 0);
        const auto p = cpr::decodeLocal(even->cpr->lat, even->cpr->lon, false, 52.258, 3.918);
        QVERIFY(qAbs(p.lat - 52.2572) < 1e-4);
        QVERIFY(qAbs(p.lon - 3.9194) < 1e-4);
    }

    void cprRoundTrip()
    {
        const double pts[][2] = {{38.9, -77.0}, {-33.9, 151.2}, {0.1, 0.1}, {60.2, 24.9}, {52.2572, 3.9194}, {-45.5, -170.25}};
        for (const auto& pt : pts) {
            uint32_t le, lo_, oe, oo;
            cpr::encode(pt[0], pt[1], false, &le, &lo_);
            cpr::encode(pt[0], pt[1], true, &oe, &oo);
            auto g = cpr::decodeGlobal(le, lo_, oe, oo, true);
            QVERIFY(g);
            QVERIFY2(geo::distanceKm(pt[0], pt[1], g->lat, g->lon) < 0.01,
                     qPrintable(QStringLiteral("%1,%2 -> %3,%4").arg(pt[0]).arg(pt[1]).arg(g->lat).arg(g->lon)));
            const auto l = cpr::decodeLocal(le, lo_, false, pt[0] + 0.7, pt[1] - 0.9);
            QVERIFY(geo::distanceKm(pt[0], pt[1], l.lat, l.lon) < 0.01);
        }
        QCOMPARE(cpr::nl(0.0), 59);
        QCOMPARE(cpr::nl(87.0), 2);
        QCOMPARE(cpr::nl(88.0), 1);
        QCOMPARE(cpr::nl(52.2572), 36);
    }

    void velocity()
    {
        Decoder d;
        auto m = d.decodeHex(QStringLiteral("8D485020994409940838175B284F"), 0);
        QVERIFY(m);
        QCOMPARE(m->typeCode, 19);
        QVERIFY2(qAbs(*m->groundSpeedKt - 159.2) < 0.1, qPrintable(QString::number(*m->groundSpeedKt)));
        QVERIFY2(qAbs(*m->trackDeg - 182.88) < 0.05, qPrintable(QString::number(*m->trackDeg)));
        QCOMPARE(*m->verticalRateFpm, -832);
    }

    void singleBitCorrection()
    {
        Decoder d;
        QByteArray b = QByteArray::fromHex("8D4840D6202CC371C32CE0576098");
        for (int bit = 5; bit < 112; bit += 7) {
            QByteArray c = b;
            c[bit / 8] = char(uint8_t(c[bit / 8]) ^ (0x80 >> (bit % 8)));
            auto m = d.decode(reinterpret_cast<const uint8_t*>(c.constData()), 0);
            QVERIFY2(m, qPrintable(QStringLiteral("bit %1").arg(bit)));
            QCOMPARE(m->correctedBit, bit);
            QCOMPARE(m->callsign, QStringLiteral("KLM1023"));
        }
        d.enableBitFix = false;
        QByteArray c = b;
        c[6] = char(uint8_t(c[6]) ^ 0x01);
        QVERIFY(!d.decode(reinterpret_cast<const uint8_t*>(c.constData()), 0));
        // two flipped bits are rejected even with fixing enabled
        d.enableBitFix = true;
        c[9] = char(uint8_t(c[9]) ^ 0x10);
        QVERIFY(!d.decode(reinterpret_cast<const uint8_t*>(c.constData()), 0));
    }

    void icaoFilter()
    {
        IcaoFilter f(60000);
        f.add(0xABCDEF, 1000);
        QVERIFY(f.contains(0xABCDEF, 2000));
        QVERIFY(!f.contains(0xABCDEF, 70000));
        QVERIFY(!f.contains(0x123456, 2000));
        f.expire(70000);
        QCOMPARE(f.size(), 0);

        // DF4 address/parity frame: accepted only after the ICAO was seen in a DF17.
        uint8_t df4[7] = {0x20, 0x00, 0x1B, 0x10, 0, 0, 0};   // DF4, altitude field
        const uint32_t icao = 0x4840D6;
        const uint32_t crc = crc24(df4, 4) ^ icao;
        df4[4] = uint8_t(crc >> 16);
        df4[5] = uint8_t(crc >> 8);
        df4[6] = uint8_t(crc);
        Decoder d;
        QVERIFY(!d.decode(df4, 0));
        QVERIFY(d.decodeHex(QStringLiteral("8D4840D6202CC371C32CE0576098"), 0));
        auto m = d.decode(df4, 10);
        QVERIFY(m);
        QCOMPARE(m->icao, icao);
        QVERIFY(m->altitudeFt.has_value());
        QVERIFY(!d.decode(df4, 10 + 61000));   // expired from the filter
    }

    void df11AllCall()
    {
        uint8_t df11[7] = {0x5D, 0x48, 0x40, 0xD6, 0, 0, 0};
        setParity(df11, 56);
        Decoder d;
        auto m = d.decode(df11, 0);
        QVERIFY(m);
        QCOMPARE(m->df, 11);
        QCOMPARE(m->icao, 0x4840D6u);
        QVERIFY(d.filter().contains(0x4840D6, 1));
        // with a non-zero interrogator code it is accepted because the address is known
        df11[6] ^= 0x05;
        QVERIFY(d.decode(df11, 2));
        Decoder fresh;
        QVERIFY(!fresh.decode(df11, 2));
    }

    void altitudeCodes()
    {
        QCOMPARE(*decodeAc12(0xC38), 38000);   // from the CPR example frame (Q=1)
        QVERIFY(!decodeAc12(0).has_value());
        // Gillham: 0x0410 style codes; check the 100 ft cycle for a known value.
        // C1=0 A1=0 C2=1 A2=0 C4=0 A4=0 M B1=0 Q=0 B2=0 D2=0 B4=0 D4=0 -> 0010...: -1200+... (2:n100=2)
        // simplest invariant: decoded Gillham altitudes are multiples of 100 ft
        for (uint32_t code : {0x0400u, 0x1000u, 0x0100u, 0x0480u}) {
            auto a = decodeAc13(code);
            if (a)
                QCOMPARE(*a % 100, 0);
        }
    }

    void builders()
    {
        Decoder d;
        auto id = d.decode(reinterpret_cast<const uint8_t*>(buildIdentification(0xA1B2C3, QStringLiteral("SDR42")).constData()), 0);
        QVERIFY(id);
        QCOMPARE(id->callsign, QStringLiteral("SDR42"));
        QCOMPARE(id->icao, 0xA1B2C3u);
        uint32_t la, lo;
        cpr::encode(38.85, -77.04, true, &la, &lo);
        auto pos = d.decode(reinterpret_cast<const uint8_t*>(buildAirbornePosition(0xA1B2C3, 12025, true, la, lo).constData()), 0);
        QVERIFY(pos);
        QCOMPARE(*pos->altitudeFt, 12025);
        QVERIFY(pos->cpr->odd);
        auto v = d.decode(reinterpret_cast<const uint8_t*>(buildVelocity(0xA1B2C3, 250, 45, 1280).constData()), 0);
        QVERIFY(v);
        QVERIFY(qAbs(*v->groundSpeedKt - 250) < 1.0);
        QVERIFY(qAbs(*v->trackDeg - 45) < 0.5);
        QCOMPARE(*v->verticalRateFpm, 1280);
    }

    void trackerRateLimitAndStale()
    {
        AircraftTracker t;
        Decoder d;
        const uint32_t icao = 0xA1B2C3;
        auto feed = [&](const QByteArray& f, qint64 now) {
            auto m = d.decode(reinterpret_cast<const uint8_t*>(f.constData()), now);
            return m ? t.update(*m, now) : QList<Event>{};
        };
        QList<Event> ev = feed(buildIdentification(icao, QStringLiteral("TEST1")), 0);
        QCOMPARE(ev.size(), 1);
        QVERIFY(!ev[0].hasPosition());
        QCOMPARE(ev[0].name, QStringLiteral("TEST1"));
        QCOMPARE(ev[0].sourceId, QStringLiteral("A1B2C3"));
        QVERIFY(feed(buildIdentification(icao, QStringLiteral("TEST1")), 100).isEmpty());

        int positions = 0;
        double lat = 38.80, lon = -77.10;
        for (int i = 0; i < 40; ++i) {          // 2 frames per second for 20 s
            const qint64 now = 1000 + i * 500;
            uint32_t la, lo;
            const bool odd = i % 2;
            cpr::encode(lat, lon, odd, &la, &lo);
            for (const Event& e : feed(buildAirbornePosition(icao, 10000, odd, la, lo), now)) {
                QVERIFY(e.hasPosition());
                QVERIFY(qAbs(*e.lat - lat) < 0.001);
                QVERIFY(qAbs(*e.altitudeM - 3048) < 0.5);
                ++positions;
            }
            lat += 0.0005;
        }
        // 20 s of positions at most one per 5 s
        QVERIFY2(positions >= 3 && positions <= 4, qPrintable(QString::number(positions)));
        feed(buildVelocity(icao, 300, 90, 0), 21000);
        const Aircraft* a = t.aircraft(icao);
        QVERIFY(a);
        QVERIFY(qAbs(*a->groundSpeedKt - 300) < 1);

        QVERIFY(t.expire(21000 + 59000).isEmpty());
        QCOMPARE(t.expire(21000 + 61000).size(), 1);
        QVERIFY(t.aircraft(icao)->stale);
        QCOMPARE(t.activeCount(), 0);
    }

    void military()
    {
        // address blocks, callsigns, civil
        QVERIFY(isMilitary(0xAE1234, QString()));                 // US military block
        QVERIFY(isMilitary(0xADF7C8, QString()));                 // first address after the N-numbers
        QVERIFY(!isMilitary(0xADF7C7, QString()));                // last civil N-number
        QVERIFY(!isMilitary(0xA1B2C3, QStringLiteral("DAL123")));
        QVERIFY(isMilitary(0x43C123, QString()));                 // UK
        QVERIFY(isMilitary(0xA1B2C3, QStringLiteral("RCH871")));
        QVERIFY(isMilitary(0xA1B2C3, QStringLiteral("PAT42")));
        QVERIFY(isMilitary(0xA1B2C3, QStringLiteral("AF1")));
        QVERIFY(!isMilitary(0xA1B2C3, QStringLiteral("RCHX1")));  // prefix must be followed by a number
        QVERIFY(!isMilitary(0xA1B2C3, QStringLiteral("SAMSON")));
        QVERIFY(militaryReason(QStringLiteral("ae07f3"), QString()).contains(QStringLiteral("US military")));
        QVERIFY(militaryReason(0xA1B2C3, QStringLiteral("CNV4021")).contains(QStringLiteral("Navy")));

        // the tracker marks military aircraft in the event
        AircraftTracker t;
        Decoder d;
        auto feed = [&](const QByteArray& f, qint64 now) {
            auto m = d.decode(reinterpret_cast<const uint8_t*>(f.constData()), now);
            return m ? t.update(*m, now) : QList<Event>{};
        };
        QList<Event> ev = feed(buildIdentification(0xAE1A2B, QStringLiteral("RCH871")), 0);
        QCOMPARE(ev.size(), 1);
        QVERIFY(ev[0].payload.value(QStringLiteral("military")).toBool());
        QVERIFY(ev[0].summary.startsWith(QStringLiteral("MIL")));
        ev = feed(buildIdentification(0xA1B2C3, QStringLiteral("DAL123")), 0);
        QVERIFY(!ev[0].payload.contains(QStringLiteral("military")));

        // DF19 (military extended squitter, AF=0) is decoded like DF17 and
        // marks the aircraft military even with a civil-looking address
        QByteArray f = buildIdentification(0xA2C4E6, QStringLiteral("TEST19"));
        auto* b = reinterpret_cast<uint8_t*>(f.data());
        b[0] = uint8_t(19 << 3);   // DF19, AF 0
        b[11] = b[12] = b[13] = 0;
        const uint32_t crc = syndrome(b, 112);
        b[11] = uint8_t(crc >> 16);
        b[12] = uint8_t(crc >> 8);
        b[13] = uint8_t(crc);
        auto m = d.decode(b, 0);
        QVERIFY(m);
        QCOMPARE(m->df, 19);
        QCOMPARE(m->callsign, QStringLiteral("TEST19"));
        ev = t.update(*m, 0);
        QCOMPARE(ev.size(), 1);
        QVERIFY(ev[0].payload.value(QStringLiteral("military")).toBool());
        QCOMPARE(ev[0].payload.value(QStringLiteral("military_reason")).toString(), QStringLiteral("DF19 military squitter"));
    }

    void emitterCategory()
    {
        QCOMPARE(emitterCategoryCode(4, 7), QStringLiteral("A7"));
        QCOMPARE(emitterCategoryCode(3, 1), QStringLiteral("B1"));
        QCOMPARE(emitterCategoryCode(2, 1), QStringLiteral("C1"));
        QCOMPARE(emitterCategoryCode(4, 0), QString());   // "no category information"
        QCOMPARE(emitterCategoryCode(11, 3), QString());
        QCOMPARE(emitterCategoryShort(QStringLiteral("A5")), QStringLiteral("Heavy"));
        QVERIFY(emitterCategoryName(QStringLiteral("a7")).contains(QStringLiteral("helicopter")));
        QVERIFY(isRotorcraftCategory(QStringLiteral("A7")));
        QVERIFY(!isRotorcraftCategory(QStringLiteral("A3")));
        QVERIFY(isHelicopterType(QStringLiteral("ec35")));
        QVERIFY(isHelicopterType(QStringLiteral("H60")));
        QVERIFY(!isHelicopterType(QStringLiteral("B738")));

        // the real KLM frame says "no category" (TC4, CA0)
        Decoder d;
        auto klm = d.decodeHex(QStringLiteral("8D4840D6202CC371C32CE0576098"), 0);
        QVERIFY(klm);
        QVERIFY(klm->category.isEmpty());

        // a helicopter: the category travels into the tracker's events
        AircraftTracker t;
        const QByteArray f = buildIdentification(0xA1B2C3, QStringLiteral("LIFE21"), 7);
        auto m = d.decode(reinterpret_cast<const uint8_t*>(f.constData()), 0);
        QVERIFY(m);
        QCOMPARE(m->category, QStringLiteral("A7"));
        QList<Event> ev = t.update(*m, 0);
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].payload.value(QStringLiteral("category")).toString(), QStringLiteral("A7"));
        QVERIFY(ev[0].payload.value(QStringLiteral("rotorcraft")).toBool());
        QVERIFY(ev[0].summary.contains(QStringLiteral("Helicopter")));
        // a large airliner is not
        const QByteArray g = buildIdentification(0xA1B2C4, QStringLiteral("DAL123"), 3);
        m = d.decode(reinterpret_cast<const uint8_t*>(g.constData()), 0);
        ev = t.update(*m, 0);
        QCOMPARE(ev[0].payload.value(QStringLiteral("category")).toString(), QStringLiteral("A3"));
        QVERIFY(!ev[0].payload.contains(QStringLiteral("rotorcraft")));
        QVERIFY(!ev[0].summary.contains(QStringLiteral("Helicopter")));
    }

    void trackerLocalDecodeFromHome()
    {
        AircraftTracker t;
        t.setHome(38.9, -77.0);
        Decoder d;
        uint32_t la, lo;
        cpr::encode(39.2, -76.6, false, &la, &lo);
        auto m = d.decode(reinterpret_cast<const uint8_t*>(buildAirbornePosition(0x111111, 5000, false, la, lo).constData()), 0);
        const QList<Event> ev = t.update(*m, 0);
        QCOMPARE(ev.size(), 1);
        QVERIFY(qAbs(*ev[0].lat - 39.2) < 0.001);
        QVERIFY(qAbs(*ev[0].lon - -76.6) < 0.001);

        AircraftTracker noHome;
        QVERIFY(noHome.update(*m, 0).isEmpty());   // single frame, no reference
    }

    void geoMath()
    {
        QVERIFY(qAbs(geo::distanceKm(0, 0, 0, 1) - 111.1951) < 0.001);
        QVERIFY(qAbs(geo::bearingDeg(0, 0, 1, 0) - 0.0) < 1e-9);
        QVERIFY(qAbs(geo::bearingDeg(0, 0, 0, 1) - 90.0) < 1e-9);
        QVERIFY(qAbs(geo::bearingDeg(0, 0, -1, 0) - 180.0) < 1e-9);
        QVERIFY(qAbs(geo::bearingDeg(0, 0, 0, -1) - 270.0) < 1e-9);
        // London -> Paris
        const double d = geo::distanceKm(51.5074, -0.1278, 48.8566, 2.3522);
        QVERIFY2(qAbs(d - 343.5) < 1.0, qPrintable(QString::number(d)));
        QVERIFY(qAbs(geo::distanceMiles(51.5074, -0.1278, 48.8566, 2.3522) - d / 1.609344) < 1e-9);
        const double b = geo::bearingDeg(51.5074, -0.1278, 48.8566, 2.3522);
        QVERIFY2(qAbs(b - 148.1) < 0.5, qPrintable(QString::number(b)));
        double la, lo;
        geo::destination(38.9, -77.0, 45.0, 100.0, &la, &lo);
        QVERIFY(qAbs(geo::distanceKm(38.9, -77.0, la, lo) - 100.0) < 1e-6);
        QVERIFY(qAbs(geo::bearingDeg(38.9, -77.0, la, lo) - 45.0) < 1e-6);
        QCOMPARE(geo::compass(350), QStringLiteral("N"));
        QCOMPARE(geo::compass(225), QStringLiteral("SW"));
    }
};

QTEST_GUILESS_MAIN(TestModeS)
#include "test_modes.moc"
