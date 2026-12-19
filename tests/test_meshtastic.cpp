// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/mesh_collector.h"
#include "lora/lora_codec.h"
#include "lora/meshtastic.h"
#include "sim/lora_synth.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::lora;
using sdrint::dsp::cf;

class TestMeshtastic : public QObject {
    Q_OBJECT
private slots:
    void defaultFrequencies()
    {
        // published US defaults for the primary channel of each preset
        QCOMPARE(meshDefaultFrequencyUs(QStringLiteral("LongFast")), 906.875e6);
        QCOMPARE(meshDefaultFrequencyUs(QStringLiteral("MediumFast")), 913.125e6);
        QCOMPARE(meshDefaultFrequencyUs(QStringLiteral("ShortFast")), 918.875e6);
        QCOMPARE(djb2("a"), 177670u);   // 5381 * 33 + 'a'
    }

    void channelHash()
    {
        const QByteArray key = QByteArray::fromHex("d4f1bb3a20290759f0bcffabcf4e6901");
        QCOMPARE(int(meshChannelHash(QStringLiteral("LongFast"), key)), 0x08);
        QCOMPARE(meshKnownChannel(0x08), QStringLiteral("LongFast"));
        QVERIFY(meshKnownChannel(0x5a).isEmpty() || meshKnownChannel(0x5a) != QLatin1String("LongFast"));
    }

    void headerParse()
    {
        sim::Rng rng(1);
        const QByteArray f = sim::meshtasticTestFrame(0x433c1a2bu, 0x12345678u, 0xdeadbeefu, 1, 3, 0x08, 25, rng);
        const auto h = parseMeshHeader(f);
        QVERIFY(h);
        QCOMPARE(h->from, 0x433c1a2bu);
        QCOMPARE(h->to, 0x12345678u);
        QCOMPARE(h->id, 0xdeadbeefu);
        QCOMPARE(h->hopLimit, 1);
        QCOMPARE(h->hopStart, 3);
        QCOMPARE(h->hopsAway(), 2);
        QCOMPARE(int(h->channel), 0x08);
        QCOMPARE(int(h->relayNode), 0x2b);
        QCOMPARE(h->encryptedBytes, 25);
        QVERIFY(!h->broadcast());
        QCOMPARE(meshNodeId(h->from), QStringLiteral("!433c1a2b"));

        QVERIFY(!parseMeshHeader(f.left(15)));
        QByteArray bad = f;
        for (int i = 4; i < 8; ++i)
            bad[i] = 0;   // from = 0
        QVERIFY(!parseMeshHeader(bad));

        MeshRadioInfo r;
        r.freqMhz = 906.875;
        r.preset = QStringLiteral("LongFast");
        r.rssiDb = -42.34;
        r.snrDb = 7.81;
        const Event e = meshEvent(*h, r, 1000);
        QCOMPARE(e.source, kSourceMesh);
        QCOMPARE(e.sourceId, QStringLiteral("!433c1a2b"));
        QCOMPARE(e.payload.value(QStringLiteral("to")).toString(), QStringLiteral("!12345678"));
        QCOMPARE(e.payload.value(QStringLiteral("channel")).toString(), QStringLiteral("LongFast"));
        QCOMPARE(e.payload.value(QStringLiteral("hops_away")).toInt(), 2);
        QCOMPARE(e.payload.value(QStringLiteral("encrypted_bytes")).toInt(), 25);
        QCOMPARE(e.payload.value(QStringLiteral("snr_db")).toDouble(), 7.8);
        QVERIFY(!e.hasPosition());
        QVERIFY(e.summary.contains(QStringLiteral("2 hops")));
    }

    void collectorEndToEnd_data()
    {
        QTest::addColumn<QString>("preset");
        QTest::addColumn<double>("rate");
        QTest::newRow("LongFast @ 1 MS/s") << QStringLiteral("LongFast") << 1e6;
        QTest::newRow("MediumFast @ 1 MS/s") << QStringLiteral("MediumFast") << 1e6;
        QTest::newRow("ShortTurbo 500k @ 2 MS/s") << QStringLiteral("ShortTurbo") << 2e6;
        QTest::newRow("LongModerate 125k LDRO @ 1 MS/s") << QStringLiteral("LongModerate") << 1e6;
    }
    void collectorEndToEnd()
    {
        QFETCH(QString, preset);
        QFETCH(double, rate);
        const MeshPreset p = *meshPreset(preset);
        MeshCollector c;
        c.setPreset(preset);
        c.setFrequency(906.875e6);
        QCOMPARE(c.tuneConfig().sampleRate, uint32_t(rate));
        QCOMPARE(c.tuneConfig().centerHz, uint32_t(906.875e6 + MeshCollector::kOffsetHz));

        sim::Rng rng(3);
        LoraParams lp;
        lp.sf = p.sf;
        lp.cr = p.cr;
        lp.ldro = autoLdro(p.sf, p.bandwidth);
        sim::LoraSynthParams sp;
        sp.sf = p.sf;
        sp.bandwidth = p.bandwidth;
        sp.sampleRate = rate;
        sp.clockErrorPpm = -9;
        sp.extraOffsetHz = -MeshCollector::kOffsetHz;
        // two packets from two nodes, back to back
        std::vector<cf> x(size_t(rate * 0.021));
        for (quint32 from : {0x11111111u, 0x22222222u}) {
            const QByteArray fr = sim::meshtasticTestFrame(from, 0xFFFFFFFFu, from ^ 0x55u, 3, 3, 0x08, 40, rng);
            const std::vector<cf> iq = sim::loraFrameIq(encodeFrame(fr, lp), sp);
            x.insert(x.end(), iq.begin(), iq.end());
            x.resize(x.size() + size_t(rate * 0.04));
        }
        sim::addNoise(x.data(), x.size(), 0.03f, rng);
        QStringList ids;
        connect(&c, &Collector::eventDecoded, this, [&](const Event& e) {
            ids << e.sourceId;
            QCOMPARE(e.payload.value(QStringLiteral("to")).toString(), QStringLiteral("broadcast"));
            QCOMPARE(e.payload.value(QStringLiteral("hops_away")).toInt(), 0);
            QCOMPARE(e.payload.value(QStringLiteral("preset")).toString(), preset);
            QVERIFY(e.payload.value(QStringLiteral("snr_db")).toDouble() > 0);
        });
        c.startOffline(rate, MeshCollector::kOffsetHz, 0);
        c.processComplex(x.data(), x.size());
        QCOMPARE(ids, (QStringList{QStringLiteral("!11111111"), QStringLiteral("!22222222")}));
        QCOMPARE(c.stats().validPackets, quint64(2));
    }
};

QTEST_GUILESS_MAIN(TestMeshtastic)
#include "test_meshtastic.moc"
