// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// UAT (978 MHz) and VDL Mode 2, from frames made here: the Reed-Solomon
// codec, and each receiver as the Data tab starts it, on samples as the
// dongle would send them (off frequency, with noise and bit errors).
#include "adsb/uat.h"
#include "collectors/radio_collectors.h"
#include "core/event.h"
#include "core/settings.h"
#include "decode/reed_solomon.h"

#include <QElapsedTimer>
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

// D8PSK as VDL Mode 2 sends it: raised-cosine pulses (alpha 0.6), added into
// x from sample `at`, hz away from the middle of the stream
void vdl2Burst(std::vector<dsp::cf>& x, size_t at, const std::vector<int>& sym, double rate, double hz, float amp)
{
    const double sps = rate / adsb::kVdl2SymbolRate, alpha = 0.6;
    auto h = [alpha](double t) {
        const double s = std::abs(t) < 1e-9 ? 1.0 : std::sin(M_PI * t) / (M_PI * t);
        const double d = 1 - 4 * alpha * alpha * t * t;
        return std::abs(d) < 1e-9 ? s * M_PI / 4 : s * std::cos(M_PI * alpha * t) / d;
    };
    const long span = long(5 * sps), len = long(double(sym.size()) * sps) + 2 * span;
    std::vector<dsp::cf> b(size_t(len), dsp::cf(0, 0));   // b[0] is sample at - span
    for (size_t k = 0; k < sym.size(); ++k) {
        const dsp::cf a = std::polar(amp, float(sym[k] * M_PI / 4));
        const long c = span + long(std::lround(double(k) * sps));
        for (long n = c - span; n <= c + span; ++n)
            if (n >= 0 && n < len)
                b[size_t(n)] += a * float(h(double(n - c) / sps));
    }
    for (long n = 0; n < len; ++n) {
        const long i = long(at) - span + n;
        if (i < 0 || size_t(i) >= x.size())
            continue;
        const double ph = 2 * M_PI * hz * double(i) / rate;
        x[size_t(i)] += b[size_t(n)] * dsp::cf(float(std::cos(ph)), float(std::sin(ph)));
    }
}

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

    void vdl2FrameParses()
    {
        const QByteArray acars = adsb::vdl2TestAcars(QStringLiteral("N12345"), QStringLiteral("H1"), '2', QStringLiteral("M01A"),
                                                     QStringLiteral("UA1234"), QStringLiteral("HELLO GROUND"));
        const QByteArray f = adsb::vdl2TestAddress(0x123456, 4, false, false) + adsb::vdl2TestAddress(0xA1B2C3, 1, false, true)
                             + QByteArray(1, '\x00') + acars;
        const std::vector<int> sym = adsb::vdl2TestSymbols({f});
        QVERIFY(sym.size() > 16);
        const auto m = adsb::parseVdl2Acars(acars);
        QVERIFY(m);
        QCOMPARE(m->registration, QStringLiteral("N12345"));
        QCOMPARE(m->label, QStringLiteral("H1"));
        QCOMPARE(m->flight, QStringLiteral("UA1234"));
        QCOMPARE(m->msgNo, QStringLiteral("M01A"));
        QCOMPARE(m->text, QStringLiteral("HELLO GROUND"));
        QVERIFY(m->downlink);
    }

    // Two bursts on two of three channels, off frequency, with noise: an
    // aircraft's message and a link frame, then a long message from the
    // ground (two Reed-Solomon blocks).
    void vdl2Receiver()
    {
        Vdl2Collector c;
        c.setFrequencies({136.975e6, 136.875e6, 136.725e6});
        const double rate = c.streamRate(), centre = c.centerHz();
        QVERIFY(std::abs(centre - 136.975e6) >= 30000 && std::abs(centre - 136.875e6) >= 30000 && std::abs(centre - 136.725e6) >= 30000);
        std::vector<dsp::cf> x(size_t(rate * 1.2), dsp::cf(0, 0));

        const QByteArray down = adsb::vdl2TestAddress(0x123456, 4, false, false) + adsb::vdl2TestAddress(0xA1B2C3, 1, false, true)
                                + QByteArray(1, '\x00')
                                + adsb::vdl2TestAcars(QStringLiteral("N12345"), QStringLiteral("H1"), '2', QStringLiteral("M01A"),
                                                      QStringLiteral("UA1234"), QStringLiteral("HELLO GROUND"));
        const QByteArray link = adsb::vdl2TestAddress(0x123456, 4, false, false) + adsb::vdl2TestAddress(0xA1B2C3, 1, false, true)
                                + QByteArray(1, '\x01') + QByteArray("\x00", 1);   // an S-frame (RR)
        vdl2Burst(x, size_t(0.15 * rate), adsb::vdl2TestSymbols({down, link}), rate, 136.975e6 + 250 - centre, 0.3f);

        QString longText;
        for (int i = 0; i < 30; ++i)
            longText += QStringLiteral("WX KIAD %1 ").arg(i, 2, 10, QLatin1Char('0'));
        const QByteArray up = adsb::vdl2TestAddress(0xABCDEF, 1, true, false) + adsb::vdl2TestAddress(0x123456, 4, false, true)
                              + QByteArray(1, '\x22')
                              + adsb::vdl2TestAcars(QStringLiteral("N54321"), QStringLiteral("QA"), 'B', {}, {}, longText);
        QVERIFY(up.size() > 260);
        std::vector<int> upSym = adsb::vdl2TestSymbols({up});
        for (size_t k : {size_t(120), size_t(400), size_t(700)})   // three bad symbols: Reed-Solomon corrects them
            for (size_t j = k; j < upSym.size(); ++j)
                upSym[j] += 4;   // the step there is wrong by pi, the rest follows on
        vdl2Burst(x, size_t(0.6 * rate), upSym, rate, 136.725e6 - 400 - centre, 0.3f);
        addNoise(x, 0.01f);

        const QList<Event> ev = runOffline(c, x, rate);
        QCOMPARE(ev.size(), 2);
        QCOMPARE(ev[0].source, kSourceAdsb);
        QCOMPARE(receiverOf(ev[0]), kSourceVdl2);
        QCOMPARE(ev[0].sourceId, QStringLiteral("A1B2C3"));
        QCOMPARE(ev[0].freqMhz, 136.975);
        QVERIFY2(ev[0].summary.contains(QStringLiteral("HELLO GROUND")) && ev[0].summary.startsWith(QStringLiteral("VDL2 · ")), qPrintable(ev[0].summary));
        QCOMPARE(ev[0].payload.value(QStringLiteral("flight")).toString(), QStringLiteral("UA1234"));
        QCOMPARE(ev[0].payload.value(QStringLiteral("direction")).toString(), QStringLiteral("downlink"));
        QCOMPARE(ev[1].sourceId, QStringLiteral("ABCDEF"));
        QCOMPARE(ev[1].freqMhz, 136.725);
        QCOMPARE(ev[1].payload.value(QStringLiteral("direction")).toString(), QStringLiteral("uplink"));
        QCOMPARE(ev[1].payload.value(QStringLiteral("text")).toString(), longText.simplified());
        QCOMPARE(c.stats().validPackets, quint64(3));   // and the link frame
    }

    // How much of a CPU core UAT takes, on noise.
    void uatLoad()
    {
        UatCollector c;
        std::vector<dsp::cf> x(size_t(c.streamRate() * 3));
        addNoise(x, 0.05f);
        QElapsedTimer t;
        t.start();
        runOffline(c, x, c.streamRate());
        const double load = t.elapsed() / 3000.0;
        qInfo("UAT: %.0f %% of a core", load * 100);
        QVERIFY(load < 1.0);
    }

    // How much of a CPU core the 8 channels take, on noise.
    void vdl2Load()
    {
        Vdl2Collector c;
        c.setFrequencies(AppSettings::defaultRadio(kSourceVdl2).freqsHz);
        std::vector<dsp::cf> x(size_t(c.streamRate() * 3));
        addNoise(x, 0.05f);
        QElapsedTimer t;
        t.start();
        runOffline(c, x, c.streamRate());
        const double load = t.elapsed() / 3000.0;
        qInfo("VDL2, 8 channels: %.0f %% of a core", load * 100);
        QVERIFY(load < 1.0);
    }
};

QTEST_GUILESS_MAIN(TestUatVdl2)
#include "test_uat_vdl2.moc"
