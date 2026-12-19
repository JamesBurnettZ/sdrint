// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/adsb_chain.h"
#include "adsb/cpr.h"
#include "sim/signal_synth.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::adsb;
using sdrint::dsp::cf;

namespace {
struct Synth {
    std::vector<cf> iq;
    QStringList sent;
    sim::Rng rng{99};

    explicit Synth(double seconds) : iq(size_t(2e6 * seconds)) {}
    void place(size_t at, const QByteArray& frame, float amp)
    {
        const int bits = frame.size() * 8;
        sim::addModesFrame(reinterpret_cast<const uint8_t*>(frame.constData()), bits, amp,
                           float(rng.uniform(0, 2 * M_PI)), iq.data() + at);
        sent << QString::fromLatin1(frame.toHex().toUpper());
    }
    std::vector<uint8_t> u8(float noise)
    {
        std::vector<cf> x = iq;
        sim::addNoise(x.data(), x.size(), noise, rng);
        std::vector<uint8_t> out(x.size() * 2);
        sim::toU8(x.data(), x.size(), out.data());
        return out;
    }
};

QList<QByteArray> aircraftFrames(uint32_t icao, const QString& cs, double lat, double lon, int alt)
{
    uint32_t la, lo, la1, lo1;
    cpr::encode(lat, lon, false, &la, &lo);
    cpr::encode(lat, lon, true, &la1, &lo1);
    return {buildIdentification(icao, cs), buildAirbornePosition(icao, alt, false, la, lo),
            buildAirbornePosition(icao, alt, true, la1, lo1), buildVelocity(icao, 420, 270, -640)};
}
} // namespace

class TestAdsbDsp : public QObject {
    Q_OBJECT

    void runScenario(float noise, float amp, int expectMin)
    {
        Synth s(0.5);
        const QList<QByteArray> a = aircraftFrames(0xA1B2C3, QStringLiteral("SDR101"), 38.95, -77.45, 33000);
        const QList<QByteArray> b = aircraftFrames(0x0D0E0F, QStringLiteral("TEST22"), 39.10, -76.70, 12000);
        size_t at = 1000;
        for (int rep = 0; rep < 3; ++rep) {
            for (int i = 0; i < 4; ++i) {
                s.place(at, a[i], amp);
                at += 4000 + size_t(s.rng.uniform(0, 3000));
                s.place(at, b[i], amp * 0.7f);
                at += 4000 + size_t(s.rng.uniform(0, 3000));
            }
        }
        // short DF11 all-call reply from aircraft A
        QByteArray df11(7, 0);
        df11[0] = char(0x5D);
        df11[1] = char(0xA1);
        df11[2] = char(0xB2);
        df11[3] = char(0xC3);
        setParity(reinterpret_cast<uint8_t*>(df11.data()), 56);
        s.place(at, df11, amp);
        const std::vector<uint8_t> u8 = s.u8(noise);

        AdsbChain chain;
        chain.setStartTime(0);
        QStringList got;
        QList<Event> events;
        chain.setMessageCallback([&](const Message& m) { got << m.hex(); });
        chain.setEventCallback([&](const Event& e) { events << e; });
        // odd chunk sizes so frames straddle block boundaries
        size_t pos = 0;
        size_t chunk = 2 * 9973;
        while (pos < u8.size()) {
            const size_t n = std::min(u8.size() - pos, chunk);
            chain.processU8(u8.data() + pos, n);
            pos += n;
            chunk = chunk == 2 * 9973 ? 2 * 131071 : 2 * 9973;
        }
        int matched = 0;
        for (const QString& h : s.sent)
            matched += got.removeOne(h) ? 1 : 0;
        QVERIFY2(matched >= expectMin, qPrintable(QStringLiteral("recovered %1 of %2").arg(matched).arg(s.sent.size())));
        QVERIFY(chain.stats().validFrames >= quint64(matched));

        // tracker output: identification + position events for both aircraft
        bool posA = false, posB = false, identA = false;
        for (const Event& e : events) {
            if (e.sourceId == QStringLiteral("A1B2C3") && e.hasPosition()) {
                posA = true;
                QVERIFY(qAbs(*e.lat - 38.95) < 0.001 && qAbs(*e.lon - -77.45) < 0.001);
                QVERIFY(qAbs(*e.altitudeM - 33000 * 0.3048) < 10);
            }
            if (e.sourceId == QStringLiteral("0D0E0F") && e.hasPosition())
                posB = true;
            if (e.sourceId == QStringLiteral("A1B2C3") && e.name == QStringLiteral("SDR101"))
                identA = true;
        }
        if (expectMin == s.sent.size()) {
            QVERIFY(posA);
            QVERIFY(posB);
            QVERIFY(identA);
        }
    }

private slots:
    void clean() { runScenario(0.01f, 0.5f, 25); }        // all 25 frames
    void noisy() { runScenario(0.06f, 0.35f, 20); }       // ~12 dB / ~9 dB SNR: at least 20 of 25

    // A restarted stream (the dongle taking turns, a settings change) starts
    // its clock at the new start time, not after all earlier samples.
    void clockRestartsWithTheStream()
    {
        adsb::AdsbChain chain;
        std::vector<uint8_t> iq(2 * 2000000, 127);   // one second at 2 MS/s
        chain.setStartTime(1'000'000);
        chain.processU8(iq.data(), iq.size());
        QCOMPARE(chain.nowMs(), qint64(1'001'000));
        chain.setStartTime(5'000'000);
        QCOMPARE(chain.nowMs(), qint64(5'000'000));
        chain.processU8(iq.data(), iq.size() / 2);
        QCOMPARE(chain.nowMs(), qint64(5'000'500));
    }

    void noFalseFramesInNoise()
    {
        Synth s(0.5);
        const std::vector<uint8_t> u8 = s.u8(0.1f);
        AdsbChain chain;
        int n = 0;
        chain.setMessageCallback([&](const Message&) { ++n; });
        chain.processU8(u8.data(), u8.size());
        QCOMPARE(n, 0);
        QVERIFY(chain.stats().preambles > 0);   // the detector did look at candidates
    }

    void spectrumTapCentre()
    {
        AdsbChain chain;
        chain.spectrumTap().setSmoothing(false);
        QList<dsp::SpectrumRow> rows;
        chain.spectrumTap().setSink([&](dsp::SpectrumRow&& r) { rows << r; });
        // carrier at +250 kHz
        std::vector<cf> x(200000);
        for (size_t i = 0; i < x.size(); ++i) {
            const double a = 2 * M_PI * 250000.0 * double(i) / 2e6;
            x[i] = cf(float(0.5 * std::cos(a)), float(0.5 * std::sin(a)));
        }
        std::vector<uint8_t> u8(x.size() * 2);
        sim::toU8(x.data(), x.size(), u8.data());
        chain.processU8(u8.data(), u8.size());
        QVERIFY(!rows.isEmpty());
        const auto& r = rows.last();
        QCOMPARE(r.centerHz, 1090e6);
        QCOMPARE(r.size(), 2048);
        int peak = 0;
        for (int i = 1; i < r.size(); ++i)
            if (r.db[i] > r.db[peak])
                peak = i;
        QCOMPARE(peak, 1024 + 256);
        QVERIFY(qAbs(r.binFrequency(peak) - 1090.25e6) < 1);
    }
};

QTEST_GUILESS_MAIN(TestAdsbDsp)
#include "test_adsb_dsp.moc"
