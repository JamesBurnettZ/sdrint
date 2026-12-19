// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Recorded IQ and WAV files go through the same collectors as live samples.
#include "adsb/cpr.h"
#include "adsb/modes.h"
#include "aprs/ax25.h"
#include "collectors/adsb_collector.h"
#include "collectors/aprs_collector.h"
#include "collectors/replay.h"
#include "sim/signal_synth.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace sdrint;
using sdrint::dsp::cf;

namespace {
QByteArray pkt(int i)
{
    return aprs::buildAx25Ui(QStringLiteral("K%1TST").arg(i), QStringLiteral("APSDRI"), {QStringLiteral("WIDE2-1")},
                             QStringLiteral("=3853.%1N/07702.12W-Replay %2").arg(10 + i).arg(i).toLatin1());
}
} // namespace

class TestReplay : public QObject {
    Q_OBJECT
private slots:
    void wavFile_data()
    {
        QTest::addColumn<int>("rate");
        QTest::newRow("44100") << 44100;
        QTest::newRow("48000") << 48000;
        QTest::newRow("96000") << 96000;
    }
    void wavFile()
    {
        QFETCH(int, rate);
        QTemporaryDir dir;
        std::vector<float> audio(size_t(rate / 10), 0.f);
        for (int i = 0; i < 4; ++i) {
            const auto a = sim::aprsFrameAudio(pkt(i), rate, 0.4);
            audio.insert(audio.end(), a.begin(), a.end());
            audio.insert(audio.end(), size_t(rate / 5), 0.f);
        }
        const QString path = dir.filePath(QStringLiteral("p.wav"));
        QString err;
        QVERIFY2(writeWav16(path, audio, rate, &err), qPrintable(err));
        WavData w;
        QVERIFY(readWav(path, w, &err));
        QCOMPARE(int(w.sampleRate), rate);
        QCOMPARE(w.mono.size(), audio.size());

        AprsCollector c;
        QList<Event> got;
        const ReplayResult r = replayWav(path, c, [&](const Event& e) { got << e; });
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.events, 4);
        QCOMPARE(got[0].sourceId, QStringLiteral("K0TST"));
        QVERIFY(got[0].hasPosition());
        QVERIFY(got[3].tsMs > got[0].tsMs);   // stamped with the recording's clock
        QVERIFY(qAbs(r.seconds - double(audio.size()) / rate) < 1e-6);
    }

    void aprsIqFile()
    {
        QTemporaryDir dir;
        const double fs = 240000;
        std::vector<float> audio(size_t(fs * 0.05), 0.f);
        for (int i = 0; i < 3; ++i) {
            const auto a = sim::aprsFrameAudio(pkt(i), fs, 0.9);
            audio.insert(audio.end(), a.begin(), a.end());
            audio.insert(audio.end(), size_t(fs * 0.1), 0.f);
        }
        std::vector<cf> iq(audio.size());
        double ph = 0;
        sim::fmModulate(audio.data(), audio.size(), fs, 3000, -100000, 0.4f, iq.data(), ph);
        sim::Rng rng(3);
        sim::addNoise(iq.data(), iq.size(), 0.04f, rng);
        std::vector<uint8_t> u8(iq.size() * 2);
        sim::toU8(iq.data(), iq.size(), u8.data());
        const QString path = dir.filePath(QStringLiteral("aprs.cu8"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(reinterpret_cast<const char*>(u8.data()), qint64(u8.size()));
        f.close();

        AprsCollector c;
        c.setFrequency(144.39e6);
        int n = 0;
        const ReplayResult r = replayAprsIq(path, fs, 100000, c, [&](const Event& e) {
            ++n;
            QCOMPARE(e.source, kSourceAprs);
            QCOMPARE(e.freqMhz, 144.39);
        });
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(n, 3);
        QVERIFY(r.realTimeFactor() > 1.0);

        // a wrong offset finds nothing (the channel is elsewhere)
        AprsCollector c2;
        QCOMPARE(replayAprsIq(path, fs, -50000, c2, {}).events, 0);
    }

    void adsbIqFile()
    {
        QTemporaryDir dir;
        std::vector<cf> iq(400000);
        uint32_t la, lo, la1, lo1;
        adsb::cpr::encode(51.5, -0.12, false, &la, &lo);
        adsb::cpr::encode(51.5, -0.12, true, &la1, &lo1);
        const QList<QByteArray> frames{adsb::buildIdentification(0x400ABC, QStringLiteral("RPLY1")),
                                       adsb::buildAirbornePosition(0x400ABC, 31000, false, la, lo),
                                       adsb::buildAirbornePosition(0x400ABC, 31000, true, la1, lo1)};
        size_t at = 1000;
        for (const QByteArray& fr : frames) {
            sim::addModesFrame(reinterpret_cast<const uint8_t*>(fr.constData()), 112, 0.5f, 0.3f, iq.data() + at);
            at += 50000;
        }
        sim::Rng rng(4);
        sim::addNoise(iq.data(), iq.size(), 0.02f, rng);
        std::vector<uint8_t> u8(iq.size() * 2);
        sim::toU8(iq.data(), iq.size(), u8.data());
        const QString path = dir.filePath(QStringLiteral("adsb.cu8"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(reinterpret_cast<const char*>(u8.data()), qint64(u8.size()));
        f.close();

        AdsbCollector c;
        QList<Event> got;
        const ReplayResult r = replayAdsbIq(path, 2e6, c, [&](const Event& e) { got << e; });
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(got.size(), 2);   // identification + one position
        QCOMPARE(got[0].name, QStringLiteral("RPLY1"));
        QVERIFY(got[1].hasPosition());
        QVERIFY(qAbs(*got[1].lat - 51.5) < 0.001);

        AdsbCollector c2;
        QVERIFY(!replayAdsbIq(path, 240000, c2, {}).ok);   // ADS-B needs 2 MS/s
    }

    void badInputs()
    {
        AprsCollector c;
        QVERIFY(!replayWav(QStringLiteral("does-not-exist.wav"), c, {}).ok);
        QTemporaryDir dir;
        QFile f(dir.filePath(QStringLiteral("x.wav")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not a wav file at all");
        f.close();
        WavData w;
        QString err;
        QVERIFY(!readWav(dir.filePath(QStringLiteral("x.wav")), w, &err));
        QVERIFY(!err.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestReplay)
#include "test_replay.moc"
