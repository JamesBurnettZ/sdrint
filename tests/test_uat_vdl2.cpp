// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// UAT (978 MHz) and VDL Mode 2, from frames made here: the Reed-Solomon
// codec, and each receiver as the Data tab starts it, on samples as the
// dongle would send them (off frequency, with noise and bit errors).
#include "adsb/uat.h"
#include "collectors/radio_collectors.h"
#include "core/event.h"
#include "decode/reed_solomon.h"

#include <QJsonObject>
#include <QTest>
#include <cmath>
#include <random>

using namespace sdrint;

namespace {

void addNoise(std::vector<dsp::cf>& x, float sigma)
{
    std::mt19937 rng(7);
    std::normal_distribution<float> n(0.f, sigma);
    for (auto& v : x)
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

// CPFSK, as UAT sends it: +-312.5 kHz, two samples a bit
void uatModulate(std::vector<dsp::cf>& x, const std::vector<uint8_t>& bits, double offsetHz, double& phase)
{
    const double rate = adsb::kUatRate;
    const double dev = 2 * M_PI * 312500 / rate, off = 2 * M_PI * offsetHz / rate;
    for (uint8_t b : bits)
        for (int s = 0; s < 2; ++s) {
            phase += (b ? dev : -dev) + off;
            x.emplace_back(0.5f * float(std::cos(phase)), 0.5f * float(std::sin(phase)));
        }
}
void silence(std::vector<dsp::cf>& x, size_t n) { x.insert(x.end(), n, dsp::cf(0, 0)); }

} // namespace

class TestUatVdl2 : public QObject {
    Q_OBJECT
private slots:
    void reedSolomonCorrects()
    {
        for (const auto& [nroots, pad] : {std::pair{14, 207}, {12, 225}, {20, 163}, {6, 6}}) {
            decode::ReedSolomon rs(0x187, 120, 1, nroots, pad);
            std::mt19937 rng{uint32_t(nroots)};
            std::vector<uint8_t> block(size_t(rs.length()));
            for (int i = 0; i < rs.dataLength(); ++i)
                block[size_t(i)] = uint8_t(rng());
            rs.encode(block.data(), block.data() + rs.dataLength());
            const std::vector<uint8_t> good = block;
            QCOMPARE(rs.decode(block.data()), 0);
            // as many errors as it can correct
            std::vector<uint8_t> bad = good;
            for (int k = 0; k < nroots / 2; ++k)
                bad[size_t(k * 5 % rs.length())] ^= uint8_t(0x5A + k);
            QCOMPARE(rs.decode(bad.data()), nroots / 2);
            QVERIFY(bad == good);
            // erasures count half: nroots - 2 erasures and one error
            bad = good;
            std::vector<int> eras;
            for (int k = 0; k < nroots - 2; ++k) {
                eras.push_back(rs.length() - 1 - k);
                bad[size_t(rs.length() - 1 - k)] = 0;
            }
            bad[3] ^= 0x81;
            QVERIFY(rs.decode(bad.data(), eras) >= 1);
            QVERIFY(bad == good);
            // too many
            bad = good;
            for (int k = 0; k <= nroots; ++k)
                bad[size_t(k)] ^= 0xFF;
            const int r = rs.decode(bad.data());
            QVERIFY(r < 0 || bad != good);
        }
    }

    void uatDownlinkParses()
    {
        const QByteArray f = adsb::uatTestLongFrame(0xA1B2C3, 38.8977, -77.0365, 4500, 120, -90, QStringLiteral("N172SP"), 1);
        const auto r = adsb::parseUatDownlink(reinterpret_cast<const uint8_t*>(f.constData()), 34);
        QVERIFY(r);
        QCOMPARE(r->payloadType, 1);
        QCOMPARE(r->report.icao, 0xA1B2C3u);
        QCOMPARE(r->report.callsign, QStringLiteral("N172SP"));
        QCOMPARE(r->report.category, QStringLiteral("A1"));
        QVERIFY(std::abs(*r->report.lat - 38.8977) < 1e-4);
        QVERIFY(std::abs(*r->report.lon + 77.0365) < 1e-4);
        QCOMPARE(*r->report.altitudeFt, 4500);
        QVERIFY(std::abs(*r->report.groundSpeedKt - 150) < 0.5);
        QVERIFY(std::abs(*r->report.trackDeg - 323.13) < 0.1);   // north-west
    }

    // Three frames from an aircraft and one from a ground station, 20 kHz off
    // frequency, with noise; the second aircraft frame has three bad bytes.
    void uatReceiver()
    {
        UatCollector c;
        std::vector<dsp::cf> x;
        double phase = 0;
        silence(x, 50000);
        for (int n = 0; n < 3; ++n) {
            const QByteArray f = adsb::uatTestLongFrame(0xA1B2C3, 38.8977 + n * 0.001, -77.0365, 4500, 120, -90, QStringLiteral("N172SP"), 1);
            std::vector<uint8_t> bits = adsb::uatTestDownlinkBits(f);
            if (n == 1)
                for (int k : {60, 140, 300})   // three bytes, one bit each
                    bits[size_t(k)] ^= 1;
            uatModulate(x, bits, 20000, phase);
            silence(x, 400000);   // 0.2 s
        }
        QByteArray up(432, '\0');
        up[0] = 0x37, up[1] = 0x50, up[2] = 0x11, up[3] = 0xC9, up[4] = 0x40, up[5] = 0x01;   // valid position
        up[8] = 0, up[9] = char(0x80 | 0);   // one info frame of 1 byte, type 0
        uatModulate(x, adsb::uatTestUplinkBits(up), 20000, phase);
        silence(x, 100000);
        addNoise(x, 0.03f);

        const QList<Event> ev = runOffline(c, x, c.streamRate());
        QCOMPARE(c.uplinks(), quint64(1));
        QVERIFY2(ev.size() >= 2, qPrintable(QString::number(ev.size())));   // the call sign, then the position
        bool position = false, name = false;
        for (const Event& e : ev) {
            QCOMPARE(e.source, kSourceAdsb);
            QCOMPARE(receiverOf(e), kSourceUat);
            QCOMPARE(e.sourceId, QStringLiteral("A1B2C3"));
            QVERIFY2(e.summary.startsWith(QStringLiteral("UAT · ")), qPrintable(e.summary));
            QCOMPARE(e.freqMhz, 978.0);
            name = name || e.name == QLatin1String("N172SP");
            if (e.hasPosition()) {
                position = true;
                QVERIFY(std::abs(*e.lat - 38.8977) < 1e-3);
                QVERIFY(std::abs(*e.altitudeM - 4500 * 0.3048) < 1);
            }
        }
        QVERIFY(position && name);
        QCOMPARE(c.stats().validPackets, quint64(4));   // all three frames and the uplink
    }
};

QTEST_GUILESS_MAIN(TestUatVdl2)
#include "test_uat_vdl2.moc"
