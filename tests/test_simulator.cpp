// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/adsb_chain.h"
#include "aprs/aprs_chain.h"
#include "aprs/aprs_parser.h"
#include "core/geo.h"
#include "collectors/radio_collectors.h"
#include "sim/sim_generator.h"
#include "sim/sim_world.h"
#include "collectors/monitor_controller.h"
#include "device/device_arbiter.h"
#include "device/sim_backend.h"
#include "radio/radio_manager.h"

#include <QJsonDocument>
#include <QSet>
#include <QtTest>

using namespace sdrint;
using namespace sdrint::sim;

class TestSimulator : public QObject {
    Q_OBJECT
private slots:
    void encodersRoundTrip()
    {
        QString dest;
        const QByteArray mice = aprsMicE(38.8977, -77.0365, 42, 135, '/', '>', 75, &dest);
        aprs::Packet p = aprs::parse(QStringLiteral("N0CALL"), dest, {}, mice);
        QCOMPARE(p.type, aprs::PacketType::MicE);
        QVERIFY(qAbs(*p.lat - 38.8977) < 0.0002);
        QVERIFY(qAbs(*p.lon - -77.0365) < 0.0002);
        QCOMPARE(*p.speedKnots, 42.0);
        QCOMPARE(*p.courseDeg, 135.0);
        QVERIFY(qAbs(*p.altitudeFt * 0.3048 - 75) < 1e-6);
        QCOMPARE(p.micEMessage, QStringLiteral("En Route"));
        // eastern hemisphere, longitude >= 100 and < 10
        for (double lon : {151.2093, 5.25, 105.5}) {
            const QByteArray m = aprsMicE(-33.8688, lon, 5, 10, '/', '>', 0, &dest);
            aprs::Packet q = aprs::parse(QStringLiteral("N0CALL"), dest, {}, m);
            QVERIFY2(qAbs(*q.lon - lon) < 0.0002, qPrintable(QString::number(*q.lon)));
            QVERIFY(qAbs(*q.lat - -33.8688) < 0.0002);
        }

        const QByteArray c = "!" + aprsCompressedPosition(38.8977, -77.0365, '/', '>', 88, 36.2);
        aprs::Packet cp = aprs::parse(QStringLiteral("N0CALL"), QStringLiteral("APRS"), {}, c);
        QVERIFY(cp.compressed);
        QVERIFY(qAbs(*cp.lat - 38.8977) < 1e-4);
        QVERIFY(qAbs(*cp.lon - -77.0365) < 1e-4);
        QCOMPARE(*cp.courseDeg, 88.0);
        QVERIFY(qAbs(*cp.speedKnots - 36.2) < 1.5);

        const QByteArray u = "=" + aprsUncompressedPosition(-12.5, 130.75, '/', '-');
        aprs::Packet up = aprs::parse(QStringLiteral("N0CALL"), QStringLiteral("APRS"), {}, u);
        QVERIFY(qAbs(*up.lat - -12.5) < 1e-4 && qAbs(*up.lon - 130.75) < 1e-4);
    }

    void worldProducesAllPacketTypes()
    {
        SimWorld w(38.9, -77.0, 144.39e6);
        QSet<aprs::PacketType> types;
        qint64 t = 1'700'000'000'000;
        for (int i = 0; i < 40; ++i, t += 60000) {
            for (const AprsTx& tx : w.aprsTransmissions(t, t + 60000)) {
                auto f = aprs::parseAx25(tx.frame);
                QVERIFY(f);
                const aprs::Packet p = aprs::parse(f->source(), f->destination(), f->path(), f->info);
                types.insert(p.type);
                if (p.hasPosition())
                    QVERIFY2(geo::distanceKm(38.9, -77.0, *p.lat, *p.lon) < 60, qPrintable(tx.tnc2));
            }
        }
        for (auto ty : {aprs::PacketType::Position, aprs::PacketType::MicE, aprs::PacketType::Object,
                        aprs::PacketType::Item, aprs::PacketType::Message, aprs::PacketType::Status,
                        aprs::PacketType::Telemetry})
            QVERIFY2(types.contains(ty), qPrintable(aprs::packetTypeName(ty)));

        // aircraft stay within range of home
        for (int i = 0; i < 100; ++i)
            w.modesTransmissions(i * 10.0, i * 10.0 + 10.0);
        for (const SimAircraft& a : w.aircraft())
            QVERIFY(geo::distanceKm(38.9, -77.0, a.lat, a.lon) <= 201);
    }

    // Somebody talks on GMRS 1 (simulated): one entry for each transmission,
    // with its frequency and length; the quiet channel next to it has none.
    void analogVoiceIsRecorded()
    {
        auto world = std::make_shared<SimWorld>(38.9, -77.0, 144.39e6);
        device::SimBackend be(1, [world](int i) { return std::unique_ptr<device::SampleGenerator>(new SimGenerator(world, i)); });
        device::DeviceArbiter arb(&be);
        MonitorController ctl(&arb);
        ctl.setRetryEnabled(false);
        ctl.setDevices(be.enumerate());
        radio::RadioManager radio(&arb, &ctl, nullptr);
        QList<Event> voice;
        connect(&radio, &radio::RadioManager::event, this, [&](const Event& e) {
            if (e.source == kSourceVoice)
                voice << e;
        });
        const quint64 id = radio.open(SimGenerator::kTalkerHz, radio::Mode::Nfm);
        radio.open(462.6125e6, radio::Mode::Nfm);                 // nobody there
        radio.open(SimGenerator::kCarrierHz, radio::Mode::Nfm);   // keyed, nobody talking
        radio.setOrigin(id, QStringLiteral("Tuner"));
        auto on = [&voice](double mhz) {
            for (const Event& x : std::as_const(voice))
                if (std::abs(x.freqMhz - mhz) < 1e-6)
                    return &x;
            return static_cast<const Event*>(nullptr);
        };
        QTRY_VERIFY_WITH_TIMEOUT(on(462.5625) && on(462.6375), 17000);
        const Event& c = *on(462.6375);
        QVERIFY2(!c.payload.value(QStringLiteral("speech")).toBool(true), qPrintable(c.summary));
        QVERIFY(c.summary.startsWith(QLatin1String("Carrier only")));
        QVERIFY(!isContact(c));   // kept, but not somebody
        const Event& e = *on(462.5625);
        QVERIFY2(e.payload.value(QStringLiteral("speech")).toBool(), qPrintable(QJsonDocument(e.payload).toJson()));
        QVERIFY(e.summary.startsWith(QLatin1String("Talked")));
        QCOMPARE(e.sourceId, QStringLiteral("462.5625 MHz"));
        QCOMPARE(e.freqMhz, 462.5625);
        const double s = e.payload.value(QStringLiteral("duration_s")).toDouble();
        QVERIFY2(s >= 2.0 && s <= 4.0, qPrintable(QString::number(s)));
        QCOMPARE(e.payload.value(QStringLiteral("via")).toString(), QStringLiteral("Tuner"));
        QVERIFY(isContact(e));
        for (const Event& x : std::as_const(voice))
            QVERIFY(x.sourceId == QLatin1String("462.5625 MHz") || x.sourceId == QLatin1String("462.6375 MHz"));
        radio.shutdown();
        arb.stopAll();
        arb.waitIdle(3000);
    }

    void aprsSamplesDecode()
    {
        auto world = std::make_shared<SimWorld>(38.9, -77.0, 144.39e6);
        world->setAprsIntervalScale(0.08);   // every station transmits within a few seconds
        SimGenerator gen(world, 0);
        aprs::AprsChain chain;
        QSet<QString> decoded;
        chain.setFrameCallback([&](const aprs::Ax25Frame& f, const QByteArray&, int) { decoded.insert(f.tnc2()); });
        device::TuneConfig cfg;
        cfg.sampleRate = 240000;
        cfg.centerHz = uint32_t(144.39e6 + 100000);
        const size_t pairs = 9600;
        std::vector<uint8_t> buf(pairs * 2);
        qint64 t = 1'700'000'000'000;
        for (int i = 0; i < 25 * 8; ++i, t += 40) {   // 8 s of samples
            gen.generate(cfg, buf.data(), pairs, t);
            chain.processU8(buf.data(), buf.size());
        }
        QVERIFY2(decoded.size() >= 8, qPrintable(QStringLiteral("decoded %1 packets").arg(decoded.size())));
        bool sawMicE = false;
        for (const QString& s : decoded)
            sawMicE |= s.startsWith(QLatin1String("N0MIC-7>"));
        QVERIFY(sawMicE);
    }

    void meshcoreSamplesDecode()
    {
        auto world = std::make_shared<SimWorld>(38.9, -77.0, 144.39e6);
        world->setAprsIntervalScale(0.05);   // every node adverts within a few seconds
        SimGenerator gen(world, 0);
        MeshcoreCollector c;
        c.setFrequencies({world->meshcoreFrequency()});
        c.setModem(world->meshcoreSf(), world->meshcoreBandwidth());
        QSet<QString> names, placed;
        QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) {
            names.insert(e.name);
            if (e.hasPosition())
                placed.insert(e.name);
        });
        const device::TuneConfig cfg = c.tuneConfig();
        c.onStreamStart(cfg);
        const size_t pairs = 40000;
        std::vector<uint8_t> buf(pairs * 2);
        qint64 t = 1'700'000'000'000;
        for (int i = 0; i < 25 * 6; ++i, t += 40) {   // 6 s
            gen.generate(cfg, buf.data(), pairs, t);
            c.onSamples(buf.data(), buf.size());
        }
        QCOMPARE(names.size(), world->meshcoreNodes().size());
        for (const SimMeshcoreNode& n : world->meshcoreNodes())
            QCOMPARE(placed.contains(n.name), n.sharesPosition);
    }

    void adsbSamplesDecode()
    {
        auto world = std::make_shared<SimWorld>(38.9, -77.0, 144.39e6);
        SimGenerator gen(world, 1);
        adsb::AdsbChain chain;
        chain.setHome(38.9, -77.0);
        chain.setStartTime(1'700'000'000'000);
        QSet<QString> withPos;
        QSet<QString> withName;
        chain.setEventCallback([&](const Event& e) {
            if (e.hasPosition())
                withPos.insert(e.sourceId);
            if (!e.name.isEmpty())
                withName.insert(e.sourceId);
        });
        device::TuneConfig cfg;
        cfg.sampleRate = 2000000;
        cfg.centerHz = 1090000000;
        const size_t pairs = 80000;
        std::vector<uint8_t> buf(pairs * 2);
        qint64 t = 1'700'000'000'000;
        for (int i = 0; i < 25 * 6; ++i, t += 40) {   // 6 s
            gen.generate(cfg, buf.data(), pairs, t);
            chain.processU8(buf.data(), buf.size());
        }
        QVERIFY2(withPos.size() >= 7, qPrintable(QString::number(withPos.size())));
        QVERIFY2(withName.size() >= 7, qPrintable(QString::number(withName.size())));
        QSet<QString> truth;
        for (const SimAircraft& a : world->aircraft())
            truth.insert(QStringLiteral("%1").arg(a.icao, 6, 16, QLatin1Char('0')).toUpper());
        for (const QString& id : withPos)
            QVERIFY(truth.contains(id));
    }
};

QTEST_GUILESS_MAIN(TestSimulator)
#include "test_simulator.moc"
