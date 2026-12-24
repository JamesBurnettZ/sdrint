// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The MeshCore decoder, fed a generated signal. The RF tests go through the
// collector with offline input.
#include "collectors/radio_collectors.h"
#include "core/settings.h"
#include "lora/lora_codec.h"
#include "lora/meshcore.h"
#include "sim/lora_synth.h"

#include <QtTest>

#include <cmath>
#include <random>

using namespace sdrint;

namespace {

void addNoise(std::vector<dsp::cf>& x, float sigma, unsigned seed = 1)
{
    std::mt19937 rng(seed);
    std::normal_distribution<float> n(0, sigma);
    for (dsp::cf& v : x)
        v += dsp::cf(n(rng), n(rng));
}

QList<Event> runOffline(RadioCollector& c, const std::vector<dsp::cf>& x, double rate)
{
    QList<Event> events;
    QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) { events << e; });
    c.startOffline(rate, c.centerHz(), 1'700'000'000'000);
    for (size_t i = 0; i < x.size(); i += 65536)
        c.processComplex(x.data() + i, std::min<size_t>(65536, x.size() - i));
    return events;
}

} // namespace

class TestDecoders : public QObject {
    Q_OBJECT
private slots:
    // A weather sensor on 433.92 MHz, as the dongle sends it: tuned 300 kHz
    // above it, at 1.024 MS/s, through the receiver the Data tab starts.
    void ismSensor()
    {
        IsmCollector c;
        const double rate = c.streamRate();
        std::vector<float> key(size_t(rate / 2), 0.f);
        auto put = [&](int us, float v) { key.insert(key.end(), size_t(us * rate / 1e6), v); };
        for (int n = 0; n < 12; ++n) {   // Nexus: ID 5A, battery good, channel 1, 21.5 C, 45 %
            for (int i = 35; i >= 0; --i) {
                put(500, 1);
                put((0x5A80D7F2DULL >> i) & 1 ? 2000 : 1000, 0);
            }
            put(500, 1);
            put(4000, 0);
        }
        key.insert(key.end(), size_t(rate / 2), 0.f);
        const double offset = 433.92e6 + 20000 - c.centerHz();   // sensors are off frequency
        std::vector<dsp::cf> x(key.size());
        for (size_t i = 0; i < x.size(); ++i) {
            const double ph = 2 * M_PI * offset * double(i) / rate;
            x[i] = dsp::cf(0.3f * key[i] * float(std::cos(ph)), 0.3f * key[i] * float(std::sin(ph)));
        }
        addNoise(x, 0.01f);
        const QList<Event> events = runOffline(c, x, rate);
        QCOMPARE(events.size(), 1);   // sent 12 times, reported once
        const Event& e = events.first();
        QCOMPARE(e.source, kSourceIsm);
        QVERIFY2(e.sourceId.startsWith(QLatin1String("Nexus")), qPrintable(e.sourceId));
        QVERIFY2(e.summary.contains(QLatin1String("temperature_C=21.5")) && e.summary.contains(QLatin1String("humidity=45")), qPrintable(e.summary));
        QCOMPARE(e.freqMhz, 433.92);
    }

    void meshcoreAdvertParses()
    {
        QByteArray key(32, '\0');
        for (int i = 0; i < 32; ++i)
            key[i] = char(0xA0 + i);
        const QByteArray f = lora::meshcoreTestAdvert(key, 1763900000, 2, 38.889512, -77.035278, QStringLiteral("Hilltop RPT"));
        const auto p = lora::parseMeshcorePacket(f);
        QVERIFY(p);
        QCOMPARE(p->routeType, 1);
        QCOMPARE(p->payloadType, lora::kMeshcorePayloadAdvert);
        QCOMPARE(p->hops, 0);
        const auto a = lora::parseMeshcoreAdvert(p->payload);
        QVERIFY(a);
        QCOMPARE(a->nodeType, 2);
        QCOMPARE(a->name, QStringLiteral("Hilltop RPT"));
        QCOMPARE(a->timestamp, 1763900000u);
        QVERIFY(a->lat && a->lon);
        QVERIFY(std::abs(*a->lat - 38.889512) < 1e-6 && std::abs(*a->lon + 77.035278) < 1e-6);
        const Event e = lora::meshcoreEvent(*a, *p, {}, 1000);
        QCOMPARE(e.source, kSourceMeshcore);
        QCOMPARE(e.sourceId, QStringLiteral("a0a1a2a3a4a5"));
        QVERIFY(e.hasPosition());
        QVERIFY(e.summary.contains(QStringLiteral("Repeater")));

        // flooded through two repeaters, transport codes, no position, 0,0 = unset
        QByteArray g = lora::meshcoreTestAdvert(key, 5, 1, 0.0, 0.0, QStringLiteral("Phone"));
        g[0] = char(0x00 | (lora::kMeshcorePayloadAdvert << 2));   // transport flood
        g.insert(1, QByteArray("\x11\x22\x33\x44", 4));
        g[5] = char(2);
        g.insert(6, QByteArray("\x5a\x6b", 2));
        const auto q = lora::parseMeshcorePacket(g);
        QVERIFY(q);
        QCOMPARE(q->hops, 2);
        QCOMPARE(q->path, QByteArray("\x5a\x6b", 2));
        const auto b = lora::parseMeshcoreAdvert(q->payload);
        QVERIFY(b && !b->lat && b->name == QStringLiteral("Phone"));

        // not MeshCore: version bits set, path too long, truncated advert
        QVERIFY(!lora::parseMeshcorePacket(QByteArray("\xd1\x00", 2)));
        QVERIFY(!lora::parseMeshcorePacket(QByteArray("\x11\x3f", 2)));
        QVERIFY(!lora::parseMeshcoreAdvert(p->payload.left(60)));
    }

    void meshcoreDecodesFromRf()
    {
        MeshcoreCollector c;
        c.setFrequencies({910.525e6});
        c.setModem(7, 62500);
        const double rate = c.streamRate();
        QByteArray key(32, '\x42');
        const QByteArray f = lora::meshcoreTestAdvert(key, 1763900000, 1, 38.95, -77.45, QStringLiteral("Sam's T-Deck"));
        lora::LoraParams lp;
        lp.sf = 7;
        lp.cr = 1;
        lp.ldro = lora::autoLdro(7, 62500);
        sim::LoraSynthParams sp;
        sp.sf = 7;
        sp.bandwidth = 62500;
        sp.sampleRate = rate;
        sp.syncWord = lora::kMeshcoreSyncWord;
        sp.carrierHz = 910.525e6;
        sp.clockErrorPpm = 8;
        sp.extraOffsetHz = 910.525e6 - c.centerHz();
        std::vector<dsp::cf> frame = sim::loraFrameIq(lora::encodeFrame(f, lp), sp);
        std::vector<dsp::cf> x(size_t(rate * 0.0213));
        x.insert(x.end(), frame.begin(), frame.end());
        // the same advert again (a repeater flooding it) is reported once
        x.insert(x.end(), size_t(rate * 0.05), dsp::cf());
        x.insert(x.end(), frame.begin(), frame.end());
        x.insert(x.end(), size_t(rate * 0.1), dsp::cf());
        addNoise(x, 0.02f);
        const QList<Event> ev = runOffline(c, x, rate);
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].source, kSourceMeshcore);
        QCOMPARE(ev[0].name, QStringLiteral("Sam's T-Deck"));
        QVERIFY(ev[0].hasPosition());
        QVERIFY(std::abs(*ev[0].lat - 38.95) < 1e-6);

        // a Meshtastic frame (sync word 0x2B) on the same channel is ignored
        sp.syncWord = 0x2B;
        std::vector<dsp::cf> y(size_t(rate * 0.01));
        frame = sim::loraFrameIq(lora::encodeFrame(f, lp), sp);
        y.insert(y.end(), frame.begin(), frame.end());
        y.insert(y.end(), size_t(rate * 0.1), dsp::cf());
        addNoise(y, 0.02f);
        MeshcoreCollector d;
        d.setFrequencies({910.525e6});
        d.setModem(7, 62500);
        QCOMPARE(runOffline(d, y, rate).size(), 0);
    }

    // Each receiver must keep up with its dongle on one core, with room to spare.
    void keepsUpInRealTime()
    {
        std::mt19937 rng(3);
        std::normal_distribution<float> n(0, 0.1f);
        auto load = [&](RadioCollector& c) {
            const double rate = c.streamRate();
            std::vector<dsp::cf> x(static_cast<size_t>(rate));   // one second of noise
            for (dsp::cf& v : x)
                v = dsp::cf(n(rng), n(rng));
            c.startOffline(rate, c.centerHz(), 0);
            QElapsedTimer t;
            t.start();
            for (int rep = 0; rep < 3; ++rep)
                for (size_t i = 0; i < x.size(); i += 16384)
                    c.processComplex(x.data() + i, std::min<size_t>(16384, x.size() - i));
            const double pct = double(t.nsecsElapsed()) / 3e9 * 100;
            qInfo("%-14s %5.1f%% of one core", qPrintable(c.name()), pct);
            return pct;
        };
        MeshcoreCollector meshcore;
        meshcore.setFrequencies(AppSettings::defaultRadio(kSourceMeshcore).freqsHz);
        for (RadioCollector* c : std::initializer_list<RadioCollector*>{&meshcore})
            QVERIFY2(load(*c) < 60, qPrintable(c->name()));
    }
};

QTEST_GUILESS_MAIN(TestDecoders)
#include "test_decoders.moc"
