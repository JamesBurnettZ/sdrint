// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "aprs/afsk_demod.h"
#include "aprs/aprs_chain.h"
#include "aprs/aprs_parser.h"
#include "aprs/ax25.h"
#include "sim/signal_synth.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::aprs;
using sdrint::dsp::cf;

namespace {
QByteArray testFrame(int i)
{
    const QByteArray info = QStringLiteral("!4903.%1N/07201.75W-SDRInt test packet %2 {}~\x7f")
                                .arg(10 + i).arg(i).toLatin1();
    return buildAx25Ui(QStringLiteral("N0CALL-%1").arg(i % 16), QStringLiteral("APSDRI"),
                       {QStringLiteral("WIDE1-1"), QStringLiteral("WIDE2-1")}, info);
}

std::vector<float> silence(double fs, double sec) { return std::vector<float>(size_t(fs * sec), 0.f); }

void append(std::vector<float>& a, const std::vector<float>& b) { a.insert(a.end(), b.begin(), b.end()); }
} // namespace

class TestAprsDsp : public QObject {
    Q_OBJECT
private slots:
    void crc16()
    {
        QCOMPARE(crc16X25(QByteArray("123456789")), uint16_t(0x906E));
        const QByteArray f = appendFcs(QByteArray("hello world"));
        QVERIFY(checkFcs(f));
        QByteArray g = f;
        g[3] = 'X';
        QVERIFY(!checkFcs(g));
    }

    void ax25RoundTrip()
    {
        const QByteArray raw = buildAx25Ui(QStringLiteral("N0CALL-9"), QStringLiteral("APRS"),
                                           {QStringLiteral("WIDE1-1*"), QStringLiteral("WIDE2-2")},
                                           QByteArray("!4903.50N/07201.75W-"));
        auto f = parseAx25(raw);
        QVERIFY(f);
        QCOMPARE(f->source(), QStringLiteral("N0CALL-9"));
        QCOMPARE(f->destination(), QStringLiteral("APRS"));
        QCOMPARE(f->path(), (QStringList{QStringLiteral("WIDE1-1*"), QStringLiteral("WIDE2-2")}));
        QCOMPARE(f->control, uint8_t(0x03));
        QCOMPARE(f->pid, 0xF0);
        QCOMPARE(f->info, QByteArray("!4903.50N/07201.75W-"));
        QCOMPARE(f->tnc2(), QStringLiteral("N0CALL-9>APRS,WIDE1-1*,WIDE2-2:!4903.50N/07201.75W-"));
        // malformed address fields are rejected
        QByteArray bad = raw;
        bad[2] = char(bad[2] | 1);
        QVERIFY(!parseAx25(bad));
        QVERIFY(!parseAx25(QByteArray(10, 'A')));
    }

    void hdlcStuffingAndFlags()
    {
        // payload full of 0xFF and 0x7E forces bit stuffing
        QByteArray info(40, char(0xFF));
        info.append(QByteArray(10, char(0x7E)));
        const QByteArray frame = buildAx25Ui(QStringLiteral("K1ABC"), QStringLiteral("APRS"), {}, info);
        const std::vector<uint8_t> tones = hdlcEncode(appendFcs(frame), 5, 2);
        HdlcDecoder d;
        QList<QByteArray> got;
        d.setCallback([&](const QByteArray& f) { got.append(f); });
        for (uint8_t t : tones)
            d.pushLineBit(t);
        QCOMPARE(got.size(), 1);
        QCOMPARE(got[0], frame);
        QCOMPARE(d.validFrames, 1u);

        // a corrupted bit is detected by the FCS
        std::vector<uint8_t> bad = tones;
        bad[5 * 8 + 100] ^= 1;
        HdlcDecoder d2;
        int n = 0;
        d2.setCallback([&](const QByteArray&) { ++n; });
        for (uint8_t t : bad)
            d2.pushLineBit(t);
        QCOMPARE(n, 0);
        QVERIFY(d2.badCrc + d2.framesDetected >= 1);

        // seven ones abort a frame in progress
        HdlcDecoder d3;
        int m = 0;
        d3.setCallback([&](const QByteArray&) { ++m; });
        for (int b = 0; b < 8; ++b)
            d3.pushDataBit((0x7E >> b) & 1);
        for (int i = 0; i < 200; ++i)
            d3.pushDataBit(i % 3 == 0);
        for (int i = 0; i < 7; ++i)
            d3.pushDataBit(1);
        QVERIFY(!d3.inFrame());
        QCOMPARE(m, 0);
    }

    void afskClean_data()
    {
        QTest::addColumn<double>("fs");
        QTest::newRow("48000") << 48000.0;
        QTest::newRow("44100") << 44100.0;
        QTest::newRow("22050") << 22050.0;
    }
    void afskClean()
    {
        QFETCH(double, fs);
        std::vector<float> audio = silence(fs, 0.1);
        for (int i = 0; i < 5; ++i) {
            append(audio, sim::aprsFrameAudio(testFrame(i), fs, 0.5));
            append(audio, silence(fs, 0.2));
        }
        AfskConfig c;
        c.sampleRate = fs;
        AfskDemodulator d(c);
        QList<QByteArray> got;
        d.hdlc().setCallback([&](const QByteArray& f) { got.append(f); });
        d.process(audio.data(), audio.size());
        QCOMPARE(got.size(), 5);
        for (int i = 0; i < 5; ++i)
            QCOMPARE(got[i], testFrame(i));
    }

    void afskNoisyWithOffset()
    {
        const double fs = 48000;
        sim::Rng rng(42);
        std::vector<float> audio = silence(fs, 0.1);
        for (int i = 0; i < 10; ++i) {
            // +/- 25 Hz tone offset and changing amplitude
            append(audio, sim::aprsFrameAudio(testFrame(i), fs, 0.3 + 0.05 * (i % 3), (i % 2 ? 25.0 : -25.0)));
            append(audio, silence(fs, 0.15));
        }
        for (float& s : audio)
            s += 0.12f * rng.gauss();   // ~5 dB SNR in the audio band
        AprsChain chain;
        QList<QByteArray> got;
        chain.setFrameCallback([&](const Ax25Frame&, const QByteArray& raw, int) { got.append(raw); });
        chain.processAudio(audio.data(), audio.size());
        QVERIFY2(got.size() >= 9, qPrintable(QStringLiteral("recovered %1 of 10").arg(got.size())));
        for (const QByteArray& f : got)
            QVERIFY(parseAx25(f).has_value());
        // the three demodulator variants must not produce duplicates
        QSet<QByteArray> uniq(got.begin(), got.end());
        QCOMPARE(uniq.size(), got.size());
    }

    void fullIqChain()
    {
        AprsChainConfig cfg;   // 240 kS/s, target 144.39 MHz, hardware at +100 kHz
        AprsChain chain(cfg);
        const double fs = cfg.inputRate;
        sim::Rng rng(7);
        std::vector<float> audio = silence(fs, 0.05);
        for (int i = 0; i < 4; ++i) {
            append(audio, sim::aprsFrameAudio(testFrame(i), fs, 0.9));
            append(audio, silence(fs, 0.1));
        }
        std::vector<cf> iq(audio.size());
        double ph = 0;
        // signal at the target = -offset in the hardware baseband, plus a
        // 1.2 kHz transmitter frequency error
        sim::fmModulate(audio.data(), audio.size(), fs, cfg.deviationHz, -cfg.offsetHz + 1200.0, 0.3f, iq.data(), ph);
        for (auto& v : iq)
            v += cf(0.02f, -0.015f);   // dongle DC offset
        sim::addNoise(iq.data(), iq.size(), 0.05f, rng);
        std::vector<uint8_t> u8(iq.size() * 2);
        sim::toU8(iq.data(), iq.size(), u8.data());

        QList<Ax25Frame> got;
        chain.setFrameCallback([&](const Ax25Frame& f, const QByteArray&, int) { got.append(f); });
        // feed in odd-sized chunks like USB transfers
        size_t pos = 0;
        while (pos < u8.size()) {
            const size_t n = std::min<size_t>(u8.size() - pos, 2 * 7777);
            chain.processU8(u8.data() + pos, n);
            pos += n;
        }
        QCOMPARE(got.size(), 4);
        for (int i = 0; i < 4; ++i) {
            QCOMPARE(got[i].source(), i == 0 ? QStringLiteral("N0CALL") : QStringLiteral("N0CALL-%1").arg(i));
            const Packet p = parse(got[i].source(), got[i].destination(), got[i].path(), got[i].info);
            QCOMPARE(p.type, PacketType::Position);
        }
        QCOMPARE(chain.stats().validFrames, 4u);
        QVERIFY(chain.stats().duplicates >= 4);   // other variants saw them too
        const double lvl = chain.takeSignalLevelDbfs();
        QVERIFY2(lvl < -5 && lvl > -20, qPrintable(QString::number(lvl)));
    }

    void spectrumCenterAndDcSpike()
    {
        AprsChainConfig cfg;
        cfg.dcBlock = false;          // keep the DC spike visible for this test
        AprsChain chain(cfg);
        auto& tap = chain.spectrumTap();
        tap.setSmoothing(false);
        tap.setFftSize(1024);
        QList<dsp::SpectrumRow> rows;
        tap.setSink([&](dsp::SpectrumRow&& r) { rows.append(r); });
        // unmodulated carrier exactly at the monitored frequency (= -offset
        // in hardware baseband) plus a DC component from the dongle
        const size_t n = 240000 / 4;
        std::vector<cf> iq(n);
        for (size_t i = 0; i < n; ++i) {
            const double a = -2 * M_PI * cfg.offsetHz * double(i) / cfg.inputRate;
            iq[i] = cf(float(0.5 * std::cos(a)), float(0.5 * std::sin(a))) + cf(0.1f, 0.1f);
        }
        chain.processComplex(iq.data(), n);
        QVERIFY(rows.size() >= 3);
        const dsp::SpectrumRow& r = rows.last();
        QCOMPARE(r.centerHz, cfg.targetHz + cfg.offsetHz);
        QCOMPARE(r.sampleRateHz, 240000.0);
        int peak = 0;
        for (int i = 1; i < r.size(); ++i)
            if (r.db[i] > r.db[peak])
                peak = i;
        QCOMPARE(peak, 512 - int(std::lround(100000 / 234.375)));   // the monitored frequency
        QVERIFY(qAbs(r.binFrequency(peak) - 144.39e6) < 120);
        const int dcBin = int(std::lround(r.binOf(cfg.targetHz + cfg.offsetHz)));
        QCOMPARE(dcBin, 512);
        QVERIFY(r.hasDcSpike);
        QCOMPARE(r.dcOffsetHz, 0.0);
        // the DC spike is the second strongest feature, far above the floor
        QVERIFY(r.db[dcBin] > r.db[300] + 40);
        QVERIFY(qAbs(r.db[dcBin] - 20 * std::log10(0.1414)) < 1.0);

        // with the DC blocker on, the spike is strongly attenuated
        AprsChainConfig cfg2;
        AprsChain chain2(cfg2);
        chain2.spectrumTap().setSmoothing(false);
        QList<dsp::SpectrumRow> rows2;
        chain2.spectrumTap().setSink([&](dsp::SpectrumRow&& rr) { rows2.append(rr); });
        chain2.processComplex(iq.data(), n);
        QVERIFY(rows2.last().db[dcBin] < r.db[dcBin] - 20);
    }
};

QTEST_GUILESS_MAIN(TestAprsDsp)
#include "test_aprs_dsp.moc"
