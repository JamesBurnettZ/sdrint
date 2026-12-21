// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The scanlist: its entries and known lists, the steps over them, and a scan
// with a simulated dongle that stops where somebody talks.
#include "collectors/monitor_controller.h"
#include "device/sim_backend.h"
#include "radio/radio_manager.h"

#include <QTemporaryDir>
#include <QtTest>
#include <atomic>
#include <cmath>

using namespace sdrint;
using namespace sdrint::radio;

namespace {
// Two transmitters that can be switched on: FM with a tone, or AM.
struct Tx {
    std::atomic<double> hz{0};   // 0: silent
    std::atomic<bool> am{false};
};
struct Band {
    Tx tx[2];
};

class Gen : public device::SampleGenerator {
public:
    explicit Gen(Band* b) : m_b(b) {}
    void generate(const device::TuneConfig& cfg, uint8_t* out, size_t pairs, qint64) override
    {
        double hz[2];
        bool am[2];
        for (int k = 0; k < 2; ++k) {
            hz[k] = m_b->tx[k].hz;
            am[k] = m_b->tx[k].am;
        }
        const double rate = cfg.sampleRate;
        for (size_t i = 0; i < pairs; ++i) {
            double re = noise(), im = noise();
            m_t += 1 / rate;
            const double tone = std::sin(2 * M_PI * 1000 * m_t);
            for (int k = 0; k < 2; ++k) {
                const double off = hz[k] - cfg.centerHz;
                if (hz[k] <= 0 || std::fabs(off) > 1e6)
                    continue;
                m_ph[k] = std::remainder(m_ph[k] + 2 * M_PI * (off + (am[k] ? 0 : 2500 * tone)) / rate, 2 * M_PI);
                const double a = am[k] ? 0.1 * (1 + 0.6 * tone) : 0.1;
                re += a * std::cos(m_ph[k]);
                im += a * std::sin(m_ph[k]);
            }
            out[2 * i] = uint8_t(std::clamp(127.5 + 127 * re, 0.0, 255.0));
            out[2 * i + 1] = uint8_t(std::clamp(127.5 + 127 * im, 0.0, 255.0));
        }
    }

private:
    double noise()
    {
        m_r ^= m_r << 13;
        m_r ^= m_r >> 7;
        m_r ^= m_r << 17;
        return (double(m_r >> 11) / double(1ull << 53) - 0.5) * 0.08;
    }
    Band* m_b;
    quint64 m_r = 88172645463325252ull;
    double m_ph[2] = {}, m_t = 0;
};

struct Rig {
    Band band;
    device::SimBackend be;
    device::DeviceArbiter arb{&be};
    MonitorController ctl{&arb};
    RadioManager radio{&arb, &ctl, nullptr};
    qsizetype sound = 0;
    explicit Rig(int dongles) : be(dongles, [this](int) { return std::make_unique<Gen>(&band); })
    {
        ctl.setRetryEnabled(false);
        ctl.setDevices(be.enumerate());
        QObject::connect(&radio, &RadioManager::audio, &radio, [this](const QByteArray& b) { sound += b.size(); });
    }
    ~Rig()
    {
        radio.shutdown();
        arb.stopAll();
        arb.waitIdle(3000);
    }
    double at() { return radio.scanStatus().freqHz; }
};

QList<ScanEntry> one(double lo, double hi = 0, double step = 0, Mode m = Mode::Nfm)
{
    ScanEntry e;
    e.loHz = lo;
    e.hiHz = hi > 0 ? hi : lo;
    e.stepHz = step;
    e.mode = m;
    return {e};
}

// every channel is in exactly one step, inside the band and off its centre
void checkPlan(const QList<ScanChannel>& ch, int maxSteps)
{
    const QList<ScanStep> plan = planScan(ch);
    QVERIFY2(plan.size() <= maxSteps, qPrintable(QString::number(plan.size())));
    QList<int> times(ch.size(), 0);
    for (const ScanStep& s : plan)
        for (const int i : s.channels) {
            ++times[i];
            const double d = std::fabs(ch[i].freqHz - s.centerHz);
            QVERIFY(d > 2000 && d < kUsableHalfHz);
        }
    QCOMPARE(times.count(1), ch.size());
}
} // namespace

class TestScanlist : public QObject {
    Q_OBJECT
private slots:
    void presets()
    {
        const auto frs = scanPreset(ScanPreset::Frs), gmrs = scanPreset(ScanPreset::Gmrs), in = scanPreset(ScanPreset::GmrsInput), cb = scanPreset(ScanPreset::Cb);
        QCOMPARE(frs.size(), 22);
        QCOMPARE(gmrs.size(), 22);
        QCOMPARE(in.size(), 8);
        QCOMPARE(cb.size(), 40);
        QCOMPARE(frs[0].loHz, 462562500.0);
        QCOMPARE(frs[6].loHz, 462712500.0);
        QCOMPARE(frs[7].loHz, 467562500.0);
        QCOMPARE(frs[13].loHz, 467712500.0);
        QCOMPARE(gmrs[14].loHz, 462550000.0);
        QCOMPARE(gmrs[21].loHz, 462725000.0);
        QCOMPARE(gmrs[19].name, QStringLiteral("GMRS 20"));
        QCOMPARE(gmrs[19].loHz, 462675000.0);
        for (int i = 0; i < 8; ++i)   // 5 MHz above what the repeater sends
            QCOMPARE(in[i].loHz - gmrs[14 + i].loHz, 5e6);
        QCOMPARE(cb[8].loHz, 27065000.0);
        QCOMPARE(cb[18].loHz, 27185000.0);
        QCOMPARE(cb[22].loHz, 27255000.0);   // out of order, as they are
        QCOMPARE(cb[39].loHz, 27405000.0);
        for (const ScanEntry& e : cb)
            QVERIFY(e.mode == Mode::Am && e.valid());
        QVERIFY(guessMode(27.185e6) == Mode::Am);
        QCOMPARE(scanChannels(frs + gmrs + in + cb).size(), 22 + 8 + 40);
    }

    void adding()
    {
        QList<ScanEntry> l;
        QCOMPARE(addToScanlist(l, scanPreset(ScanPreset::Frs)), 22);
        QCOMPARE(addToScanlist(l, scanPreset(ScanPreset::Gmrs)), 0);   // the same frequencies: both names
        QCOMPARE(l.size(), 22);
        QCOMPARE(l[0].name, QStringLiteral("FRS 1 / GMRS 1"));
        QCOMPARE(addToScanlist(l, scanPreset(ScanPreset::Frs)), 0);
        QCOMPARE(l[0].name, QStringLiteral("FRS 1 / GMRS 1"));
        QCOMPARE(addToScanlist(l, scanPreset(ScanPreset::GmrsInput)), 8);
    }

    void typed()
    {
        double lo = 0, hi = 0;
        QVERIFY(parseScanRange(QStringLiteral("462.5625"), &lo, &hi));
        QVERIFY(lo == 462562500 && hi == lo);
        QVERIFY(parseScanRange(QStringLiteral("462.725 - 462.55"), &lo, &hi));
        QVERIFY(lo == 462550000 && hi == 462725000);
        QVERIFY(parseScanRange(QStringLiteral("462550–462725 kHz"), &lo, &hi));
        QVERIFY(lo == 462550000 && hi == 462725000);
        QVERIFY(parseScanRange(QStringLiteral("26.965 to 27.405 MHz"), &lo, &hi));
        QVERIFY(lo == 26965000 && hi == 27405000);
        for (const char* bad : {"", "-", "462-", "1-2", "462-463-464", "abc", "5"})
            QVERIFY2(!parseScanRange(QString::fromLatin1(bad), &lo, &hi), bad);
    }

    void channelsAndSteps()
    {
        QCOMPARE(one(144e6, 148e6, 5000)[0].channels(), 801);
        QVERIFY(!one(100e6, 1000e6, 5000)[0].valid());   // too many
        auto l = one(462.5e6, 462.6e6, 12500) + one(462.55e6, 0, 0, Mode::Am);
        auto ch = scanChannels(l);
        QCOMPARE(ch.size(), 9);
        QVERIFY(ch[4].freqHz == 462.55e6 && ch[4].mode == Mode::Am);   // its own line wins
        QCOMPARE(scanChannels(l, {462550000}).size(), 8);
        l[0].on = false;
        QCOMPARE(scanChannels(l).size(), 1);
        checkPlan(scanChannels(scanPreset(ScanPreset::Cb)), 1);
        checkPlan(scanChannels(scanPreset(ScanPreset::Gmrs) + scanPreset(ScanPreset::GmrsInput)), 2);
        checkPlan(scanChannels(one(144e6, 148e6, 12500)), 4);
        checkPlan(scanChannels(one(144e6, 148e6, 5000)), 8);
        checkPlan(scanChannels(one(88.1e6, 107.9e6, 200000, Mode::Wfm)), 30);
        QElapsedTimer t;
        t.start();
        checkPlan(scanChannels(one(400e6, 499e6, 5000)), 150);
        QVERIFY2(t.elapsed() < 1500, qPrintable(QString::number(t.elapsed())));
    }

    void stored()
    {
        QTemporaryDir dir;
        {
            Rig r(0);
            r.radio.load(dir.path());
            auto l = scanPreset(ScanPreset::Cb) + one(144e6, 148e6, 5000);
            l[3].on = false;
            r.radio.setScanlist(l);
            r.radio.setScanConfig({12, 5});
        }
        Rig r(0);
        r.radio.load(dir.path());
        QCOMPARE(r.radio.scanlist().size(), 41);
        QVERIFY(!r.radio.scanlist()[3].on);
        QCOMPARE(r.radio.scanlist()[0].name, QStringLiteral("CB 1"));
        QVERIFY(r.radio.scanlist()[0].mode == Mode::Am);
        QCOMPARE(r.radio.scanlist()[40].channels(), 801);
        QCOMPARE(r.radio.scanConfig().squelchDb, 12.0);
        QCOMPARE(r.radio.scanConfig().resumeSec, 5);
        QString err;
        QVERIFY(!r.radio.startScan(&err) && !err.isEmpty());   // no dongle
    }

    void stopsAndGoesOn()
    {
        Rig r(1);
        QString err;
        QVERIFY(!r.radio.startScan(&err));   // nothing on it
        r.radio.setScanlist(scanPreset(ScanPreset::Gmrs) + scanPreset(ScanPreset::GmrsInput));
        r.radio.setScanConfig({8, 1});
        QVERIFY(r.radio.startScan(&err));
        QTRY_VERIFY(r.radio.scanStatus().running);
        QTest::qWait(1500);
        QCOMPARE(r.at(), 0.0);   // noise does not stop it
        QCOMPARE(r.sound, 0);
        r.band.tx[0].hz = 467.675e6;
        QTRY_COMPARE(r.at(), 467.675e6);
        QTRY_VERIFY(r.radio.scanStatus().open && r.sound > 20000);
        QCOMPARE(r.radio.heardFrequency(), 467.675e6);
        r.band.tx[0].hz = 0;
        QTRY_COMPARE(r.at(), 0.0);
        const ScanEntry& e = r.radio.scanlist()[27];
        QVERIFY(e.loHz == 467.675e6 && e.heard == 1 && e.lastHz == e.loHz && e.lastMs > 0);
        r.band.tx[0].hz = 462.5625e6;   // 12.5 kHz from its neighbours
        QTRY_COMPARE(r.at(), 462.5625e6);
        r.band.tx[1].hz = 467.6e6;
        r.radio.skipScan();
        QTRY_COMPARE(r.at(), 467.6e6);   // passes over the first one, and does not mistake a neighbour for it
        r.radio.holdScan(true);
        r.band.tx[1].hz = 0;
        QTest::qWait(1800);
        QCOMPARE(r.at(), 467.6e6);
        r.radio.holdScan(false);
        QTRY_COMPARE(r.at(), 0.0);
        QTest::qWait(500);
        QCOMPARE(r.at(), 0.0);
        r.radio.stopScan();
        QTRY_COMPARE(r.arb.sessionCount(), 0);
    }

    void cbAndRange()
    {
        Rig r(1);
        r.radio.setScanConfig({8, 1});
        r.band.tx[0].am = true;
        r.band.tx[0].hz = 27.185e6;
        r.radio.setScanlist(scanPreset(ScanPreset::Cb));
        QVERIFY(r.radio.startScan(nullptr));
        QTRY_COMPARE(r.at(), 27.185e6);
        QTRY_VERIFY(r.sound > 20000);
        QVERIFY(r.radio.scanStatus().mode == Mode::Am);
        // the list changes while it scans
        r.band.tx[1].hz = 155.01e6;
        r.radio.setScanlist(one(154e6, 156e6, 5000));
        QTRY_COMPARE(r.at(), 155.01e6);
        QTRY_COMPARE(r.radio.scanlist()[0].lastHz, 155.01e6);
        r.radio.setScanlist({});
        QVERIFY(!r.radio.scanWanted());
        QTRY_COMPARE(r.arb.sessionCount(), 0);
    }

    // What was asked for last has the only dongle; with two, one each.
    void sharesTheDongles()
    {
        SweepConfig c;
        c.ranges = {{450e6, 470e6}};
        using St = RadioManager::State;
        {
            Rig r(1);
            r.radio.setScanlist(scanPreset(ScanPreset::Frs));
            const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
            QTRY_VERIFY(r.radio.status(a).state == St::Live);
            QVERIFY(r.radio.startScan(nullptr));
            QTRY_VERIFY(r.radio.scanStatus().running);
            QVERIFY(r.radio.status(a).state == St::Sweeping);
            r.radio.listen(a);
            QTRY_VERIFY(r.radio.status(a).state == St::Live);
            QVERIFY(r.radio.scanWanted() && !r.radio.scanStatus().running);
            r.radio.close(a);
            QTRY_VERIFY(r.radio.scanStatus().running);
            QVERIFY(r.radio.startSweep(c, nullptr));
            QTRY_COMPARE(r.radio.sweepDevices().size(), 1);
            QVERIFY(!r.radio.scanStatus().running);
            r.radio.stopSweep();
            QTRY_VERIFY(r.radio.scanStatus().running);
        }
        Rig r(2);
        r.radio.setScanlist(scanPreset(ScanPreset::Frs));
        r.band.tx[0].hz = 460.45e6;
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QVERIFY(r.radio.startScan(nullptr));
        QTRY_VERIFY(r.radio.scanStatus().running);
        QTRY_VERIFY(r.radio.status(a).vfo.open);
        QTest::qWait(200);
        r.sound = 0;
        QTest::qWait(400);
        QCOMPARE(r.sound, 0);   // the scan is what is listened to
        r.radio.focus(a);
        QTRY_VERIFY(r.sound > 0);
        r.radio.chooseScanlistDevice(r.radio.status(a).device);   // the other one: they change places
        QTRY_VERIFY(r.radio.scanStatus().running && r.radio.status(a).state == St::Live);
        QVERIFY(r.radio.scanStatus().device != r.radio.status(a).device);
        QCOMPARE(r.radio.scanStatus().device, r.radio.chosenScanlistDevice());
    }
};

QTEST_GUILESS_MAIN(TestScanlist)
#include "test_scanlist.moc"
