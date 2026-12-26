// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Finding LoRa in a sweep step without knowing its settings.
#include "radio/lora_scan.h"
#include "radio/wide_receiver.h"
#include "radio/plan.h"
#include "sim/lora_synth.h"

#include <QElapsedTimer>
#include <QThread>
#include <QtTest>
#include <random>

using namespace sdrint;
using cf = std::complex<float>;

namespace {
constexpr double kFs = radio::kSampleRate;   // 2.048 MHz, as the sweeps
constexpr size_t kStep = size_t(0.060 * kFs); // one sweep step

// noise of power 1 in the whole 2 MHz
std::vector<cf> noise(size_t n, unsigned seed)
{
    std::mt19937 g(seed);
    std::normal_distribution<float> d(0.f, float(std::sqrt(0.5)));
    std::vector<cf> x(n);
    for (cf& v : x)
        v = cf(d(g), d(g));
    return x;
}

// adds s, scaled to snrDb in bandwidth bw, starting at sample `at` of x (s
// may start before x: from = how much of s to skip)
void add(std::vector<cf>& x, const std::vector<cf>& s, double snrDb, double bw, size_t at = 0, size_t from = 0)
{
    double p = 0;
    for (const cf& v : s)
        p += std::norm(v);
    p /= double(s.size());
    const double want = std::pow(10.0, snrDb / 10) * bw / kFs;   // noise in bw is bw/fs
    const float g = float(std::sqrt(want / p));
    for (size_t i = 0; at + i < x.size() && from + i < s.size(); ++i)
        x[at + i] += g * s[from + i];
}

std::vector<cf> loraIq(int sf, double bw, double offsetHz, int dataSymbols, unsigned seed)
{
    sim::LoraSynthParams p;
    p.sf = sf;
    p.bandwidth = bw;
    p.sampleRate = kFs;
    p.preamble = 8;
    p.extraOffsetHz = offsetHz;
    std::mt19937 g(seed);
    std::vector<int> ids(static_cast<size_t>(dataSymbols));
    for (int& v : ids)
        v = int(g() % (1u << sf));
    return sim::loraFrameIq(ids, p);
}
} // namespace

class TestLoraScan : public QObject {
    Q_OBJECT

    static std::vector<radio::LoraDetection> scan(const std::vector<cf>& x, double center)
    {
        static radio::LoraScanner s(kFs);
        return s.scan(x.data(), x.size(), center);
    }

private slots:
    void finds_data()
    {
        QTest::addColumn<int>("sf");
        QTest::addColumn<double>("bw");
        QTest::addColumn<double>("freq");      // where it is sent
        QTest::addColumn<double>("center");    // where the dongle is
        QTest::addColumn<double>("snr");
        QTest::addColumn<QString>("plan");
        QTest::newRow("Meshtastic LongFast") << 11 << 250000.0 << 906.875e6 << 906.5e6 << 0.0 << "Meshtastic LongFast";
        QTest::newRow("LongFast below the noise") << 11 << 250000.0 << 906.875e6 << 907.2e6 << -10.0 << "Meshtastic LongFast";
        QTest::newRow("Meshtastic LongSlow") << 12 << 125000.0 << 905.3125e6 << 905.0e6 << 0.0 << "Meshtastic LongSlow";
        QTest::newRow("Meshtastic MediumFast") << 9 << 250000.0 << 913.125e6 << 913.6e6 << 3.0 << "Meshtastic MediumFast";
        QTest::newRow("Meshtastic ShortTurbo") << 7 << 500000.0 << 926.75e6 << 926.3e6 << 5.0 << "Meshtastic ShortTurbo";
        QTest::newRow("LoRaWAN uplink SF7") << 7 << 125000.0 << 903.1e6 << 903.5e6 << 3.0 << "LoRaWAN uplink";
        QTest::newRow("LoRaWAN uplink SF10") << 10 << 125000.0 << 904.5e6 << 904.0e6 << 0.0 << "LoRaWAN uplink";
        QTest::newRow("LoRaWAN downlink") << 12 << 500000.0 << 923.9e6 << 924.2e6 << 0.0 << "LoRaWAN downlink";
        QTest::newRow("MeshCore") << 7 << 62500.0 << 910.525e6 << 910.0e6 << 5.0 << "MeshCore";
        QTest::newRow("unknown, 433 MHz") << 9 << 125000.0 << 433.92e6 << 434.0e6 << 5.0 << "";
    }
    void finds()
    {
        QFETCH(int, sf);
        QFETCH(double, bw);
        QFETCH(double, freq);
        QFETCH(double, center);
        QFETCH(double, snr);
        QFETCH(QString, plan);
        // the step falls in the middle of a long packet: data symbols only
        const std::vector<cf> pkt = loraIq(sf, bw, freq - center, 200, unsigned(sf * 7 + int(bw / 1000)));
        const size_t skip = size_t(13 * (double(1 << sf) / bw) * kFs);   // past the preamble
        std::vector<cf> x = noise(kStep, 1);
        add(x, pkt, snr, bw, 0, std::min(skip, pkt.size() / 2));
        const auto found = scan(x, center);
        QVERIFY2(!found.empty(), "not found");
        const radio::LoraDetection& d = found.front();
        QCOMPARE(d.sf, sf);
        QCOMPARE(d.bandwidth, bw);
        QCOMPARE(d.plan, plan);
        QVERIFY2(std::fabs(d.freqHz - freq) < (plan.isEmpty() ? bw / 8 : 1.0), qPrintable(QString::number(d.freqHz - freq)));
        QCOMPARE(int(found.size()), 1);
    }

    // a short packet that takes part of the step, preamble and all
    void shortPacket()
    {
        const std::vector<cf> pkt = loraIq(7, 125000, 902.9e6 - 903.4e6, 10, 5);
        QVERIFY(pkt.size() < kStep / 2);
        std::vector<cf> x = noise(kStep, 2);
        add(x, pkt, 0, 125000, kStep / 3);
        const auto found = scan(x, 903.4e6);
        QCOMPARE(int(found.size()), 1);
        QCOMPARE(found.front().sf, 7);
        QCOMPARE(found.front().plan, QStringLiteral("LoRaWAN uplink"));
    }

    // two at once, in one step
    void two()
    {
        std::vector<cf> x = noise(kStep, 3);
        add(x, loraIq(11, 250000, 906.875e6 - 906.4e6, 200, 1), 3, 250000, 0, 40000);
        add(x, loraIq(7, 125000, 905.7e6 - 906.4e6, 200, 2), 3, 125000, 0, 4000);
        const auto found = scan(x, 906.4e6);
        QCOMPARE(int(found.size()), 2);
        QStringList plans;
        for (const auto& d : found)
            plans << d.plan;
        plans.sort();
        QCOMPARE(plans, QStringList({QStringLiteral("LoRaWAN uplink"), QStringLiteral("Meshtastic LongFast")}));
    }

    // nothing but LoRa counts
    void notLora_data()
    {
        QTest::addColumn<QString>("what");
        for (const char* w : {"noise", "carrier", "FM voice", "4-FSK", "wide noise block", "strong FM"})
            QTest::newRow(w) << QString::fromLatin1(w);
    }
    void notLora()
    {
        QFETCH(QString, what);
        std::vector<cf> x = noise(kStep, 4);
        std::vector<cf> s(kStep);
        std::mt19937 g(9);
        double ph = 0;
        const double f0 = 230e3;
        for (size_t i = 0; i < kStep; ++i) {
            const double t = double(i) / kFs;
            double f = f0;
            if (what == QLatin1String("FM voice") || what == QLatin1String("strong FM"))
                f += 3000 * std::sin(2 * M_PI * 1000 * t) + 1500 * std::sin(2 * M_PI * 370 * t);
            else if (what == QLatin1String("4-FSK"))
                f += (int((t * 4800)) * 2654435761u % 4 * 2 - 3) * 600.0;
            ph += 2 * M_PI * f / kFs;
            s[i] = cf(float(std::cos(ph)), float(std::sin(ph)));
        }
        if (what == QLatin1String("wide noise block")) {   // a digital signal 200 kHz wide
            std::vector<cf> n = noise(kStep, 11);
            double acc = 0;
            for (size_t i = 0; i < kStep; ++i) {   // crude: noise shifted and summed over 10 samples
                std::complex<double> v = 0;
                for (int k = 0; k < 10 && i >= size_t(k); ++k)
                    v += std::complex<double>(n[i - size_t(k)]);
                acc += 2 * M_PI * 300e3 / kFs;
                s[i] = cf(v * std::polar(1.0, acc));
            }
        }
        if (what != QLatin1String("noise"))
            add(x, s, what == QLatin1String("strong FM") ? 60 : 30, 25000);
        const auto found = scan(x, 906e6);
        QVERIFY2(found.empty(), qPrintable(found.empty() ? QString() : loraModulationText(found.front())));
    }

    // a whole sweep step, every rate, in well under its own 60 ms
    void fastEnough()
    {
        std::vector<cf> x = noise(kStep, 5);
        add(x, loraIq(11, 250000, 300e3, 200, 3), 0, 250000, 0, 40000);
        scan(x, 906.5e6);   // warm
        QElapsedTimer t;
        t.start();
        for (int i = 0; i < 5; ++i)
            scan(x, 906.5e6);
        const double ms = t.elapsed() / 5.0;
        qInfo("one 60 ms step scanned in %.1f ms", ms);
        QVERIFY(ms < 60);
    }

    // noise and voice at random places, many times over: never LoRa
    void noFalseAlarms()
    {
        int alarms = 0;
        for (unsigned seed = 100; seed < 160; ++seed) {
            std::vector<cf> x = noise(kStep, seed);
            if (seed % 2) {   // and an FM voice signal somewhere
                std::vector<cf> s(kStep);
                double ph = 0;
                const double f0 = (double(seed % 17) - 8) * 100e3;
                for (size_t i = 0; i < kStep; ++i) {
                    ph += 2 * M_PI * (f0 + 2500 * std::sin(2 * M_PI * (300 + seed) * double(i) / kFs)) / kFs;
                    s[i] = std::polar(1.f, float(ph));
                }
                add(x, s, 20 + double(seed % 30), 25000);
            }
            alarms += int(!scan(x, 915e6).empty());
        }
        QCOMPARE(alarms, 0);
    }

    // how weak it can be: found in 9 of 10 steps at least down to these
    void sensitivity_data()
    {
        QTest::addColumn<int>("sf");
        QTest::addColumn<double>("bw");
        QTest::addColumn<double>("snr");
        QTest::newRow("SF7 125 kHz") << 7 << 125000.0 << -3.0;
        QTest::newRow("SF9 250 kHz") << 9 << 250000.0 << -6.0;
        QTest::newRow("SF11 250 kHz") << 11 << 250000.0 << -10.0;
        QTest::newRow("SF12 125 kHz") << 12 << 125000.0 << -12.0;
    }
    void sensitivity()
    {
        QFETCH(int, sf);
        QFETCH(double, bw);
        QFETCH(double, snr);
        QString line;
        int atLimit = 0;
        for (double db = snr - 6; db <= snr + 0.1; db += 3) {
            int hits = 0;
            for (unsigned seed = 0; seed < 10; ++seed) {
                std::vector<cf> x = noise(kStep, 200 + seed);
                const std::vector<cf> pkt = loraIq(sf, bw, 250e3, 200, seed);
                add(x, pkt, db, bw, 0, pkt.size() / 3 + seed * 777);
                const auto f = scan(x, 906e6);
                hits += int(!f.empty() && f.front().sf == sf && f.front().bandwidth == bw);
                if (!f.empty() && (f.front().sf != sf || f.front().bandwidth != bw))
                    line += QStringLiteral(" [as %1]").arg(loraModulationText(f.front()));
                else if (f.empty())
                    line += QStringLiteral(" [-]");
            }
            line += QStringLiteral("  %1 dB: %2/10").arg(db).arg(hits);
            atLimit = hits;
        }
        qInfo("%s", qPrintable(line));
        QVERIFY2(atLimit >= 9, qPrintable(line));
    }

    // the sweep receiver hands its steps in a LoRa band to the search, and
    // reports what it finds; switched off, or out of the bands, it does not
    void sweepReceiver_data()
    {
        QTest::addColumn<bool>("on");
        QTest::addColumn<double>("txHz");
        QTest::newRow("on") << true << 906.875e6;
        QTest::newRow("off") << false << 906.875e6;
        QTest::newRow("not a LoRa band") << true << 446.875e6;
    }
    void sweepReceiver()
    {
        QFETCH(bool, on);
        QFETCH(double, txHz);
        radio::WideReceiver rx(QStringLiteral("x"));
        QList<radio::LoraDetection> found;
        QMutex m;
        connect(&rx, &radio::WideReceiver::loraFound, &rx, [&](quint64 serial, const radio::LoraDetection& d) {
            QCOMPARE(serial, quint64(3));
            QMutexLocker l(&m);
            found << d;
        }, Qt::DirectConnection);
        rx.setLoraScan(on);
        radio::SweepPlan p;
        p.centersHz = {txHz - 0.75e6, txHz + 0.75e6};
        p.dwellMs = 60;
        p.serial = 3;
        rx.setSweep(p);

        // a node that sends one long packet after another
        const std::vector<cf> pkt = loraIq(11, 250000, 0, 400, 8);
        static std::atomic<double> tuned;
        tuned = p.centersHz.first();
        rx.attachRetuner([](uint32_t hz) { tuned = hz; return true; });
        device::TuneConfig c;
        c.sampleRate = uint32_t(kFs);
        c.centerHz = uint32_t(tuned.load());
        rx.onStreamStart(c);
        std::vector<cf> buf(40960);   // 20 ms, one USB transfer
        std::mt19937 g(1);
        std::normal_distribution<float> nd(0.f, 0.01f);
        size_t at = 0;
        double ph = 0;
        for (int k = 0; k < 100; ++k) {   // 2 s
            const double rel = txHz - tuned.load();
            for (cf& v : buf) {
                ph += 2 * M_PI * rel / kFs;
                v = cf(nd(g), nd(g)) + 0.02f * pkt[at] * std::polar(1.f, float(ph));
                at = (at + 1) % pkt.size();
            }
            rx.processComplex(buf.data(), buf.size());
            QThread::msleep(2);   // the retune helper and the LoRa search run
        }
        QThread::msleep(300);
        QMutexLocker l(&m);
        if (!on || txHz < 900e6) {
            QVERIFY(found.isEmpty());
            return;
        }
        QVERIFY(found.size() >= 4);
        for (const auto& d : found) {
            QCOMPARE(d.plan, QStringLiteral("Meshtastic LongFast"));
            QCOMPARE(d.freqHz, 906.875e6);
        }
    }

    void plans()
    {
        double f = 0;
        QCOMPARE(radio::loraPlan(906.88e6, 250000, 11, &f), QStringLiteral("Meshtastic LongFast"));
        QCOMPARE(f, 906.875e6);
        QCOMPARE(radio::loraPlan(902.31e6, 125000, 9, &f), QStringLiteral("LoRaWAN uplink"));
        QCOMPARE(f, 902.3e6);
        QCOMPARE(radio::loraPlan(902.31e6, 125000, 12, &f), QStringLiteral("Meshtastic LongSlow, another channel"));   // no LoRaWAN uplink is SF12
        QCOMPARE(radio::loraPlan(910.0e6, 500000, 9, &f), QString());
        QCOMPARE(radio::loraPlan(907.125e6, 250000, 11, &f), QStringLiteral("Meshtastic LongFast, another channel"));
        QVERIFY(radio::inLoraBand(915e6) && !radio::inLoraBand(450e6) && radio::overlapsLoraBand(927e6, 929e6));
    }

private:
    static QString loraModulationText(const radio::LoraDetection& d)
    {
        return QStringLiteral("%1 at %2 MHz, ratio %3").arg(radio::loraModulation(d.sf, d.bandwidth)).arg(d.freqHz / 1e6, 0, 'f', 4).arg(d.ratio);
    }
};

QTEST_GUILESS_MAIN(TestLoraScan)
#include "test_lora_scan.moc"
