// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Channels, sweeps, the hit list, and how the dongles are shared out.
#include "collectors/monitor_controller.h"
#include "dsp/channelizer.h"
#include "fake_backend.h"
#include "radio/radio_manager.h"

#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>
#include <functional>

using namespace sdrint::dsp;
using namespace sdrint::radio;
using namespace sdrint;

namespace {
constexpr double kRate = 2048000;

// Runs a signal through one channel; returns the channel's output samples.
std::vector<cf> runChannel(const std::vector<cf>& in, double offsetHz, double cutoffHz, int decim)
{
    OlsChannelizer c;
    c.configure(kRate);
    OlsChannel ch;
    if (!ch.configure(c, offsetHz, cutoffHz, decim))
        return {};
    std::vector<cf> out, blk(size_t(ch.samplesPerBlock()));
    for (size_t i = 0; i < in.size(); i += 5000) {   // odd chunk sizes, like USB transfers
        c.push(in.data() + i, std::min<size_t>(5000, in.size() - i), [&] {
            ch.extract(c, blk.data());
            out.insert(out.end(), blk.begin(), blk.end());
        });
    }
    return out;
}

std::vector<cf> tone(size_t n, double hz, double amp = 0.5)
{
    std::vector<cf> v(n);
    for (size_t i = 0; i < n; ++i) {
        const double a = 2 * M_PI * hz * double(i) / kRate;
        v[i] = cf(float(amp * std::cos(a)), float(amp * std::sin(a)));
    }
    return v;
}

// Noise plus optional NBFM transmissions (1 kHz tone, 3 kHz deviation) at
// absolute frequencies, as the dongle would deliver them when tuned to centerHz.
struct Air {
    QList<double> txHz;
    double phase[8] = {};
    double t = 0;
    QRandomGenerator rng{42};
    void fill(std::vector<cf>& out, double centerHz)
    {
        for (cf& v : out) {
            const double nI = (rng.generateDouble() - 0.5) * 0.02, nQ = (rng.generateDouble() - 0.5) * 0.02;
            v = cf(float(nI), float(nQ));
            for (int k = 0; k < txHz.size(); ++k) {
                if (std::fabs(txHz[k] - centerHz) > 1e6)
                    continue;   // the dongle's filter
                const double inst = (txHz[k] - centerHz) + 3000 * std::sin(2 * M_PI * 1000 * t);
                phase[k] += 2 * M_PI * inst / kRate;
                v += cf(float(0.05 * std::cos(phase[k])), float(0.05 * std::sin(phase[k])));
            }
            t += 1 / kRate;
        }
    }
};

// Feeds a receiver like a dongle that can be retuned.
void run(WideReceiver& rx, Air& air, double centerHz, double seconds)
{
    static std::atomic<double> tuned;
    tuned = centerHz;
    rx.attachRetuner([](uint32_t hz) { tuned = hz; return true; });
    device::TuneConfig c;
    c.sampleRate = uint32_t(kRate);
    c.centerHz = uint32_t(centerHz);
    rx.onStreamStart(c);
    std::vector<cf> buf(40960);   // 20 ms, one USB transfer
    for (double done = 0; done < seconds; done += 0.02) {
        air.fill(buf, tuned.load());
        rx.processComplex(buf.data(), buf.size());
        QThread::msleep(1);   // let the retune helper thread run
    }
}

// Strength of a tone in audio, relative to the total (0..1).
double toneShare(const std::vector<int16_t>& pcm, double hz, double rate)
{
    double re = 0, im = 0, tot = 0;
    for (size_t i = 0; i < pcm.size(); ++i) {
        re += pcm[i] * std::cos(2 * M_PI * hz * double(i) / rate);
        im += pcm[i] * std::sin(2 * M_PI * hz * double(i) / rate);
        tot += double(pcm[i]) * pcm[i];
    }
    if (tot <= 0)
        return 0;
    return 2 * (re * re + im * im) / double(pcm.size()) / tot;
}


class DummyCollector : public Collector {
public:
    DummyCollector(QString n, QString s) : m_name(std::move(n)), m_src(std::move(s)) {}
    QString name() const override { return m_name; }
    QString source() const override { return m_src; }
    device::TuneConfig tuneConfig() const override { return {}; }
    double displayCenterHz() const override { return 0; }
    double sampleRate() const override { return 240000; }
    void setSpectrumOptions(int, int) override {}
    void onSamples(const uint8_t*, size_t) override {}

private:
    QString m_name, m_src;
};

struct Rig {
    test::FakeBackend be;
    device::DeviceArbiter arb{&be};
    MonitorController ctl{&arb};
    DummyCollector aprs{QStringLiteral("APRS"), QStringLiteral("aprs")};
    RadioManager radio{&arb, &ctl, nullptr};
    explicit Rig(int dongles) : be(dongles)
    {
        ctl.setRetryEnabled(false);
        ctl.addCollector(&aprs, std::shared_ptr<device::SampleSink>(&aprs, [](device::SampleSink*) {}));
        ctl.setDevices(be.enumerate());
    }
    ~Rig()
    {
        radio.shutdown();
        arb.stopAll();
        arb.waitIdle(3000);
    }
    bool live(quint64 id) { return radio.status(id).state == RadioManager::State::Live; }
    bool is(quint64 id, RadioManager::State s) { return radio.status(id).state == s; }
};
using St = RadioManager::State;
} // namespace

class TestRadio : public QObject {
    Q_OBJECT
private slots:
    // A tone exactly on the channel frequency comes out as a constant phasor:
    // right amplitude, no frequency error, no phase jumps between blocks.
    void toneOnChannelIsSteady_data()
    {
        QTest::addColumn<double>("offset");
        QTest::addColumn<int>("decim");
        QTest::newRow("nbfm +312.7k") << 312700.0 << 64;
        QTest::newRow("nbfm -611.3k") << -611300.0 << 64;
        QTest::newRow("nbfm on a bin") << 250000.0 << 64;
        QTest::newRow("wfm +400.1k") << 400100.0 << 8;
    }
    void toneOnChannelIsSteady()
    {
        QFETCH(double, offset);
        QFETCH(int, decim);
        const std::vector<cf> out = runChannel(tone(kRate / 2, offset), offset, decim == 64 ? 8000 : 100000, decim);
        QVERIFY(out.size() > 1000);
        double maxJump = 0;
        // skip the filter's start-up (first block)
        for (size_t i = 200; i + 1 < out.size(); ++i) {
            QVERIFY2(std::abs(std::abs(out[i]) - 0.5) < 0.01, qPrintable(QString::number(std::abs(out[i]))));
            maxJump = std::max(maxJump, double(std::abs(std::arg(out[i + 1] * std::conj(out[i])))));
        }
        QVERIFY2(maxJump < 0.01, qPrintable(QString("phase step %1 rad").arg(maxJump)));
    }

    // A tone 3 kHz above the channel comes out as a 3 kHz tone.
    void offsetToneKeepsFrequency()
    {
        const std::vector<cf> out = runChannel(tone(kRate / 2, 312700 + 3000), 312700, 8000, 64);
        const double rate = kRate / 64;
        double sum = 0;
        int n = 0;
        for (size_t i = 200; i + 1 < out.size(); ++i, ++n)
            sum += std::arg(out[i + 1] * std::conj(out[i]));
        QCOMPARE(qRound(sum / n * rate / (2 * M_PI)), 3000);
    }

    // A strong signal two channels away is filtered out.
    void rejectsNeighbour()
    {
        const std::vector<cf> out = runChannel(tone(kRate / 2, 312700 + 25000), 312700, 8000, 64);
        double p = 0;
        for (size_t i = 200; i < out.size(); ++i)
            p += std::norm(out[i]);
        p /= double(out.size() - 200);
        QVERIFY2(10 * std::log10(p / 0.25) < -60, qPrintable(QString::number(10 * std::log10(p / 0.25))));
    }

    void plansWideRange()
    {
        QList<PlanChannel> ch;
        for (int i = 0; i < 321; ++i)   // 144-148 MHz in 12.5 kHz steps
            ch.append({144e6 + i * 12500.0, 8000});
        const QList<Batch> b = planBatches(ch);
        QVERIFY(b.size() >= 3 && b.size() <= 4);
        int n = 0;
        for (const Batch& x : b)
            n += int(x.channels.size());
        QCOMPARE(n, 321);
    }

    void frequencies()
    {
        QCOMPARE(parseFrequency(QStringLiteral("460.45")), 460450000.0);
        QCOMPARE(parseFrequency(QStringLiteral(" 460,175 MHz ")), 460175000.0);
        QCOMPARE(parseFrequency(QStringLiteral("460450 kHz")), 460450000.0);
        QCOMPARE(parseFrequency(QStringLiteral("5")), 0.0);
        QCOMPARE(parseFrequency(QStringLiteral("abc")), 0.0);
        // measured a little off, on the channel raster of the band
        QCOMPARE(snapFrequency(460447500, 8000), 460450000.0);
        QCOMPARE(snapFrequency(460180500, 8000), 460181250.0);
        QCOMPARE(snapFrequency(162401000, 8000), 162400000.0);
        QCOMPARE(snapFrequency(101.13e6, 150000), 101.1e6);
        QVERIFY(isDongleSpur(460.8e6, 2500));
        QVERIFY(!isDongleSpur(460.45e6, 2500));
        QVERIFY(!isDongleSpur(460.8e6, 12000));
    }

    // Two signals in one dongle's band, heard at the same time and apart.
    void twoChannelsAtOnce()
    {
        WideReceiver rx(QStringLiteral("x"));
        std::vector<int16_t> pcm[2];
        int taps[3] = {};
        connect(&rx, &WideReceiver::audio, &rx, [&](quint64 id, const QByteArray& b) {
            const auto* p = reinterpret_cast<const int16_t*>(b.constData());
            if (id <= 2)
                pcm[id - 1].insert(pcm[id - 1].end(), p, p + b.size() / 2);
        }, Qt::DirectConnection);
        connect(&rx, &WideReceiver::tapped, &rx, [&](quint64 id, const decode::TapPtr&) { ++taps[id - 1]; }, Qt::DirectConnection);
        Vfo a, b, c;
        a.id = 1;
        a.freqHz = 460.45e6;
        b.id = 2;
        b.freqHz = 460.175e6;
        c.id = 3;
        c.freqHz = 460.6e6;   // nothing there
        rx.setChannels({a, b, c}, 460.3e6);
        Air air;
        air.txHz = {460.45e6, 460.175e6};
        run(rx, air, 460.3e6, 1.5);
        const auto st = rx.states();
        QVERIFY(st[1].open);
        QVERIFY(st[2].open);
        QVERIFY(!st[3].open);
        for (const auto& p : pcm) {
            QVERIFY2(p.size() > size_t(WideReceiver::kAudioRate), qPrintable(QString::number(p.size())));
            const double s = toneShare(p, 1000, WideReceiver::kAudioRate);
            QVERIFY2(s > 0.8, qPrintable(QString::number(s)));
        }
        QVERIFY(taps[0] > 50 && taps[1] > 50);
        QVERIFY2(taps[2] < 10, qPrintable(QString::number(taps[2])));   // decoders are not fed noise
    }

    void quietBandStaysClosed()
    {
        WideReceiver rx(QStringLiteral("x"));
        int audio = 0;
        connect(&rx, &WideReceiver::audio, &rx, [&] { ++audio; }, Qt::DirectConnection);
        QList<Vfo> v;
        for (int i = 0; i < 10; ++i) {
            Vfo x;
            x.id = quint64(i + 1);
            x.freqHz = 462.55e6 + 25e3 * i;
            v.append(x);
        }
        rx.setChannels(v, 462.4e6);
        Air air;
        run(rx, air, 462.4e6, 2.0);
        QCOMPARE(audio, 0);
        for (const VfoState& s : rx.states())
            QCOMPARE(s.hits, 0);
    }

    // A sweep reports every step, and the signals are found where they are.
    void sweepFindsSignals()
    {
        WideReceiver rx(QStringLiteral("x"));
        HitList hits;
        QList<int> steps;
        connect(&rx, &WideReceiver::swept, &rx, [&](const SweepChunk& c) {
            QCOMPARE(c.serial, quint64(7));
            steps << c.step;
            const double lo = c.centerHz - WideReceiver::kStepHz / 2, hi = lo + WideReceiver::kStepHz;
            auto peaks = findPeaks(c.db.constData(), int(c.db.size()), c.centerHz - double(c.db.size() / 2) * c.binHz, c.binHz, 10);
            peaks.erase(std::remove_if(peaks.begin(), peaks.end(), [&](const Peak& p) { return p.freqHz < lo || p.freqHz >= hi; }), peaks.end());
            hits.swept(lo, hi, peaks);
        }, Qt::DirectConnection);
        SweepPlan p;
        p.centersHz = {459.25e6, 460.75e6, 462.25e6};
        p.dwellMs = 60;
        p.serial = 7;
        rx.setSweep(p);
        Air air;
        air.txHz = {458.9125e6, 460.45e6, 462.5625e6};
        run(rx, air, 459.25e6, 2.5);
        QVERIFY2(steps.size() >= 6, qPrintable(QString::number(steps.size())));
        for (qsizetype i = 0; i < steps.size(); ++i)
            QCOMPARE(steps[i], int(i % 3));
        QList<double> found;
        for (const Hit& h : hits.hits())
            if (h.service.isEmpty() && h.seen > 0) {
                found << h.freqHz;
                QVERIFY(h.widthHz > 4000 && h.widthHz < 20000);
                QCOMPARE(h.activePercent(), 100);
            }
        std::sort(found.begin(), found.end());
        QCOMPARE(found, (QList<double>{458.9125e6, 460.45e6, 462.5625e6}));
    }

    void hitList()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("hits.json"));
        {
            HitList l;
            l.load(path);
            QVERIFY(l.service(kSourceAprs));
            const quint64 id = l.add(460.45e6, Mode::Nfm, true);
            QCOMPARE(l.add(460.45e6, Mode::Nfm, true), id);
            l.identified(id, QStringLiteral("C4FM"), QStringLiteral("P25 Phase 1"), Hit::Confirmed);
            l.identified(id, QStringLiteral("FM"), QStringLiteral("Analog voice"), Hit::Likely);   // a guess does not undo it
            QCOMPARE(l.find(id)->protocol, QStringLiteral("P25 Phase 1"));
            QVERIFY(!l.find(id)->listed());   // tuned to, not found by a sweep
            l.swept(462e6, 463e6, {Peak{462.5624e6, 9000, 20}});
            l.swept(462e6, 463e6, {});
            QCOMPARE(l.at(462.5625e6)->activePercent(), 50);
            QVERIFY(l.at(462.5625e6)->isNew);
            QVERIFY(!l.at(462.5625e6)->listed());   // only once it is verified
            l.identified(l.at(462.5625e6)->id, QStringLiteral("FM"), QStringLiteral("Analog voice"), Hit::Likely);
            QVERIFY(!l.at(462.5625e6)->listed());
            l.swept(460e6, 461e6, {Peak{460.8e6, 2500, 25}});
            l.identified(l.at(460.8e6)->id, QStringLiteral("4FSK"), QStringLiteral("NXDN96"), Hit::Confirmed);
            QVERIFY(l.at(460.8e6)->listed());   // found and verified
            l.markAllKnown();
            QVERIFY(!l.at(462.5625e6)->isNew);
            l.setNote(id, QStringLiteral("county"));
            QVERIFY(!l.find(id)->settled());   // it could be a control channel
            l.setChannel(id, decode::ChannelUse::Control, true);
            l.setChannel(id, decode::ChannelUse::Unknown, true);   // too short a look changes nothing
            QVERIFY(l.find(id)->settled() && l.find(id)->control());
            l.save();
        }
        HitList l;
        l.load(path);
        QCOMPARE(l.at(460.45e6)->note, QStringLiteral("county"));
        QCOMPARE(l.at(460.45e6)->confidence, Hit::Confirmed);
        QVERIFY(l.at(460.45e6)->control() && !l.at(460.45e6)->markedControl);
        QVERIFY(!l.at(460.8e6));   // the dongle's own clock
        l.swept(462e6, 463e6, {Peak{462.6125e6, 9000, 20}});
        l.setIgnored(l.at(462.6125e6)->id, true);
        l.clearFound();   // everything
        QVERIFY(!l.at(460.45e6));
        QVERIFY(!l.at(462.5625e6));
        QVERIFY(l.service(kSourceAprs));
        QVERIFY(l.at(462.6125e6));   // ignored: kept, ...
        l.clearIgnored();
        QVERIFY(!l.at(462.6125e6));   // ... until those are cleared
    }

    // ---------------------------------------------------- sharing the dongles

    void oneDongleServesNeighbours()
    {
        Rig r(1);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm), b = r.radio.open(460.175e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a) && r.live(b));
        QCOMPARE(r.arb.sessionCount(), 1);
        QCOMPARE(r.radio.status(a).device, r.radio.status(b).device);
    }

    void oneDongleFarApart()
    {
        Rig r(1);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm), b = r.radio.open(162.4e6, Mode::Nfm);
        QTRY_VERIFY(r.live(b) && r.is(a, St::Waiting));
        r.radio.focus(a);   // its tab is brought to the front
        QTRY_VERIFY(r.live(a) && r.is(b, St::Waiting));
        QCOMPARE(r.arb.sessionCount(), 1);
        QCOMPARE(r.be.opens(0), 1);   // only retuned, not opened again
        r.radio.close(a);
        QTRY_VERIFY(r.live(b));
        r.radio.close(b);
        QTRY_COMPARE(r.arb.sessionCount(), 0);
    }

    void twoDonglesFarApart()
    {
        Rig r(2);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm), b = r.radio.open(162.4e6, Mode::Nfm), c = r.radio.open(460.175e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a) && r.live(b) && r.live(c));
        QCOMPARE(r.arb.sessionCount(), 2);
        QCOMPARE(r.radio.status(a).device, r.radio.status(c).device);
        // one is unplugged: what does not fit waits
        r.radio.focus(a);
        r.be.setPresent(r.radio.status(b).device == QLatin1String("fake:0") ? 0 : 1, false);
        r.ctl.setDevices(r.be.enumerate());
        QTRY_VERIFY(r.live(a) && r.live(c) && r.is(b, St::Waiting));
    }

    void taking_turns()
    {
        Rig r(1);
        auto cfg = r.radio.config();
        cfg.turnsSec = 5;
        r.radio.setConfig(cfg);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm), b = r.radio.open(162.4e6, Mode::Nfm);
        QTRY_VERIFY(r.live(b));
        QTRY_VERIFY_WITH_TIMEOUT(r.live(a), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(r.live(b), 8000);
    }

    void sweepAndSignal()
    {
        SweepConfig c;
        c.ranges = {{450e6, 470e6}};
        {
            Rig r(1);   // what was asked for last
            const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
            QTRY_VERIFY(r.live(a));
            QVERIFY(r.radio.startSweep(c, nullptr));
            QTRY_VERIFY(r.is(a, St::Sweeping));
            r.radio.listen(a);
            QTRY_VERIFY(r.live(a));
            QVERIFY(r.radio.sweepWanted());
            r.radio.close(a);
            QTRY_VERIFY(r.radio.deviceUse(QStringLiteral("fake:0")).contains(QStringLiteral("sweep")));
            r.radio.stopSweep();
            QTRY_COMPARE(r.arb.sessionCount(), 0);
        }
        Rig r(2);   // one each
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        QVERIFY(r.radio.startSweep(c, nullptr));
        QTRY_COMPARE(r.arb.sessionCount(), 2);
        QTRY_VERIFY(r.live(a));
    }

    void receiversAreLentAndGivenBack()
    {
        Rig r(1);
        r.ctl.start(QStringLiteral("aprs"));
        QTRY_VERIFY(r.ctl.isActive(QStringLiteral("aprs")));
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        QVERIFY(!r.ctl.isSelected(QStringLiteral("aprs")));
        QCOMPARE(r.radio.pausedSources(), QStringList{QStringLiteral("aprs")});
        r.radio.close(a);
        QTRY_VERIFY(r.ctl.isActive(QStringLiteral("aprs")));
    }

    void receiverStartedLaterGetsTheDongle()
    {
        Rig r(1);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        r.ctl.start(QStringLiteral("aprs"));
        QTRY_COMPARE(r.ctl.status(QStringLiteral("aprs")).state, device::OwnerState::Running);
        QTRY_VERIFY(r.is(a, St::Yielded));
        QTest::qWait(500);
        QCOMPARE(r.ctl.status(QStringLiteral("aprs")).state, device::OwnerState::Running);   // and keeps it
        r.radio.listen(a);
        QTRY_VERIFY(r.live(a));
    }

    // "Take turns" on: a tab and a receiver share the dongle in turns, both
    // ways round: the tab opened on the receiver's dongle, and the receiver
    // started on the tab's.
    void tabAndReceiverTakeTurns()
    {
        const QString aprs = QStringLiteral("aprs");
        Rig r(1);
        r.radio.setTurnMsForTest(600);
        r.ctl.start(aprs);
        QTRY_VERIFY(r.ctl.isActive(aprs));
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        QVERIFY(!r.ctl.isActive(aprs));
        QTRY_VERIFY_WITH_TIMEOUT(r.ctl.status(aprs).state == device::OwnerState::Running, 3000);   // the receiver's turn
        QTRY_VERIFY(r.is(a, St::Waiting));
        QVERIFY(r.radio.status(a).text.contains(QStringLiteral("receivers")));
        QTRY_VERIFY_WITH_TIMEOUT(r.live(a), 3000);   // and the tab's again
        QVERIFY(!r.ctl.isActive(aprs));
        QTRY_VERIFY_WITH_TIMEOUT(r.ctl.status(aprs).state == device::OwnerState::Running, 3000);
        r.radio.close(a);
        QTest::qWait(1500);
        QCOMPARE(r.ctl.status(aprs).state, device::OwnerState::Running);   // alone again: keeps it
    }

    void receiverStartedLaterTakesTurns()
    {
        const QString aprs = QStringLiteral("aprs");
        Rig r(1);
        r.radio.setTurnMsForTest(600);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        r.ctl.start(aprs);
        QTRY_COMPARE(r.ctl.status(aprs).state, device::OwnerState::Running);
        QVERIFY(!r.is(a, St::Yielded));
        QTRY_VERIFY_WITH_TIMEOUT(r.live(a), 3000);   // its turn came round
        QTRY_VERIFY_WITH_TIMEOUT(r.ctl.status(aprs).state == device::OwnerState::Running, 3000);
    }

    void receiverGetsTheOtherDongle()
    {
        Rig r(2);
        r.ctl.start(QStringLiteral("aprs"));
        QTRY_VERIFY(r.ctl.isActive(QStringLiteral("aprs")));
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        QVERIFY(r.ctl.isActive(QStringLiteral("aprs")));
        QVERIFY(r.radio.status(a).device != r.ctl.status(QStringLiteral("aprs")).deviceId);
    }

    // The user picks the dongle.
    void chosenDongle()
    {
        const QString d0 = QStringLiteral("fake:0"), d1 = QStringLiteral("fake:1");
        Rig r(2);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm), b = r.radio.open(460.175e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a) && r.live(b));
        const QString first = r.radio.status(a).device, other = first == d0 ? d1 : d0;
        r.radio.chooseDevice(b, other);   // neighbours, but on different dongles now
        QTRY_VERIFY(r.live(a) && r.live(b));
        QCOMPARE(r.radio.status(b).device, other);
        r.radio.chooseDevice(a, other);   // both on the second one
        QTRY_VERIFY(r.live(a) && r.live(b) && r.radio.status(a).device == other);
        QTRY_COMPARE(r.arb.sessionCount(), 1);
        // the sweep goes where it is told; what is free moves out of its way
        r.radio.chooseDevice(a, {});
        r.radio.chooseDevice(b, {});
        SweepConfig c;
        c.ranges = {{450e6, 470e6}};
        const QString mine = r.radio.status(a).device, theirs = mine == d0 ? d1 : d0;
        r.radio.chooseSweepDevices({mine});
        QVERIFY(r.radio.startSweep(c, nullptr));
        QTRY_VERIFY(r.radio.sweepDevices() == QStringList{mine} && r.live(a));
        QCOMPARE(r.radio.status(a).device, theirs);
        r.radio.chooseSweepDevices({theirs});   // and while it runs
        QTRY_VERIFY(r.radio.sweepDevices() == QStringList{theirs} && r.live(a));
        QCOMPARE(r.radio.status(a).device, mine);
        r.radio.stopSweep();
        // unplugged: the other one will do until it is back
        r.radio.chooseDevice(a, d1);
        QTRY_VERIFY(r.live(a) && r.radio.status(a).device == d1);
        r.be.setPresent(1, false);
        r.ctl.setDevices(r.be.enumerate());
        QTRY_VERIFY(r.live(a) && r.radio.status(a).device == d0);
    }

    // One dongle scans; every other one that is free verifies.
    void sweepWithSeveral()
    {
        const QString d0 = QStringLiteral("fake:0"), d1 = QStringLiteral("fake:1"), d2 = QStringLiteral("fake:2");
        Rig r(3);
        SweepConfig c;
        c.ranges = {{459e6, 461.5e6}};   // two steps: the fake dongles are slow
        c.dwellMs = 20;
        QVERIFY(r.radio.startSweep(c, nullptr));
        QTRY_COMPARE(r.radio.sweepDevices().size(), 3);
        QTRY_COMPARE(r.arb.sessionCount(), 3);
        const auto scanning = [&] {
            int n = 0;
            for (const QString& d : r.radio.sweepDevices())
                n += r.radio.deviceUse(d) == QLatin1String("sweeping");
            return n == 1 && r.radio.deviceUse(r.radio.sweepScanner()) == QLatin1String("sweeping");
        };
        QVERIFY(scanning());
        const int passes = r.radio.sweepPasses();
        QTRY_VERIFY_WITH_TIMEOUT(r.radio.sweepPasses() > passes + 1, 60000);   // over and over (slow on CI's Macs)
        // a signal takes one that verifies: the scan goes on
        QString scanner = r.radio.sweepScanner();
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        QCOMPARE(r.radio.sweepDevices().size(), 2);
        QCOMPARE(r.radio.sweepScanner(), scanner);
        r.radio.close(a);
        QTRY_COMPARE(r.radio.sweepDevices().size(), 3);
        QCOMPARE(r.radio.sweepScanner(), scanner);
        // the user picks one: it does everything, though the others are free
        const QString one = scanner == d1 ? d2 : d1;
        r.radio.chooseSweepDevices({one});
        QTRY_COMPARE(r.radio.sweepScanner(), one);
        QCOMPARE(r.radio.sweepDevices(), QStringList{one});
        QTRY_COMPARE(r.arb.sessionCount(), 1);
        const int alone = r.radio.sweepPasses();
        QTRY_VERIFY_WITH_TIMEOUT(r.radio.sweepPasses() > alone, 60000);
        // two: the first one scans, the third dongle stays out of it
        r.radio.chooseSweepDevices({one, d0});
        QTRY_COMPARE(r.radio.sweepDevices().size(), 2);
        QVERIFY(r.radio.sweepDevices().contains(d0));
        QCOMPARE(r.radio.sweepScanner(), one);
        QVERIFY(scanning());
        // it is unplugged: another takes over
        scanner = r.radio.sweepScanner();
        r.be.setPresent(scanner == d1 ? 1 : 2, false);
        r.ctl.setDevices(r.be.enumerate());
        QTRY_COMPARE(r.radio.sweepDevices(), QStringList{d0});
        QCOMPARE(r.radio.sweepScanner(), d0);
        QVERIFY(scanning());
        r.radio.stopSweep();
        QTRY_COMPARE(r.arb.sessionCount(), 0);
        // a single pass ends by itself
        c.continuous = false;
        QVERIFY(r.radio.startSweep(c, nullptr));
        QTRY_VERIFY_WITH_TIMEOUT(!r.radio.sweepWanted(), 60000);
        QCOMPARE(r.radio.sweepPasses(), 1);
    }

    // One dongle chosen to sweep, another to verify; or only the one that verifies.
    void sweepAndVerifyDongles()
    {
        const QString d0 = QStringLiteral("fake:0"), d1 = QStringLiteral("fake:1"), d2 = QStringLiteral("fake:2");
        Rig r(3);
        SweepConfig c;
        c.ranges = {{459e6, 461.5e6}};
        r.radio.chooseScanDevice(d2);
        r.radio.chooseVerifyDevices({d0});
        QCOMPARE(r.radio.chosenScanDevice(), d2);
        QCOMPARE(r.radio.chosenVerifyDevices(), QStringList{d0});
        QVERIFY(r.radio.startSweep(c, nullptr));
        QTRY_COMPARE(r.radio.sweepDevices().size(), 2);
        QCOMPARE(r.radio.sweepScanner(), d2);
        QVERIFY(r.radio.sweepDevices().contains(d0));
        r.radio.chooseScanDevice({});   // any other than the one that verifies
        QTRY_COMPARE(r.radio.sweepDevices().size(), 2);
        QVERIFY(r.radio.sweepDevices().contains(d0));
        QVERIFY(r.radio.sweepScanner() != d0);
        r.radio.chooseVerifyDevices({});   // all that are free again
        QVERIFY(r.radio.chosenSweepDevices().isEmpty());
        QTRY_COMPARE(r.radio.sweepDevices().size(), 3);
        r.radio.chooseScanDevice(d1);
        r.radio.chooseVerifyDevices({d1});   // the same one
        QTRY_COMPARE(r.radio.sweepDevices(), QStringList{d1});
    }

    // A sweep on a dongle of the user's choice leaves the receivers on the others alone.
    void sweepTakesOnlyItsDongle()
    {
        Rig two(2);
        two.ctl.start(QStringLiteral("aprs"));
        QTRY_VERIFY(two.ctl.isActive(QStringLiteral("aprs")));
        const QString aprsOn = two.ctl.status(QStringLiteral("aprs")).deviceId;
        const QString other = aprsOn == QLatin1String("fake:0") ? QStringLiteral("fake:1") : QStringLiteral("fake:0");
        two.radio.chooseSweepDevices({other});
        SweepConfig c;
        c.ranges = {{459e6, 461.5e6}};
        QVERIFY(two.radio.startSweep(c, nullptr));
        QTRY_COMPARE(two.radio.sweepDevices(), QStringList{other});
        QVERIFY(two.ctl.isActive(QStringLiteral("aprs")));
        QVERIFY(two.radio.pausedSources().isEmpty());
    }

    // Picking a dongle that a receiver uses takes it; the receiver can have it back.
    void chosenDongleOfAReceiver()
    {
        Rig r(2);
        r.ctl.start(QStringLiteral("aprs"));
        QTRY_VERIFY(r.ctl.isActive(QStringLiteral("aprs")));
        const QString dev = r.ctl.status(QStringLiteral("aprs")).deviceId;
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a) && r.radio.status(a).device != dev);
        r.radio.chooseDevice(a, dev);
        QTRY_VERIFY(r.live(a) && r.radio.status(a).device == dev);
        QCOMPARE(r.radio.pausedSources(), QStringList{QStringLiteral("aprs")});
        r.radio.chooseDevice(a, {});   // stays, and nothing else moves
        QTRY_VERIFY(r.live(a));
        r.radio.close(a);
        QTRY_VERIFY(r.ctl.isActive(QStringLiteral("aprs")));
    }

    // A control channel announces a call; it is followed and left again.
    void followsCalls_data()
    {
        QTest::addColumn<int>("dongles");
        QTest::addColumn<double>("callHz");
        QTest::addColumn<bool>("controlStays");
        QTest::newRow("one dongle, same band") << 1 << 460.6375e6 << true;
        QTest::newRow("one dongle, far away") << 1 << 453.2e6 << false;
        QTest::newRow("two dongles, far away") << 2 << 453.2e6 << true;
    }
    void followsCalls()
    {
        QFETCH(int, dongles);
        QFETCH(double, callHz);
        QFETCH(bool, controlStays);
        Rig r(dongles);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        decode::P25Grant g;
        g.freqHz = qint64(callHz);
        g.target = 3101;
        emit r.radio.decoder(a)->granted(g);
        QVERIFY(!r.radio.follow(a).active);   // not asked to
        r.radio.setFollow(a, true);
        decode::P25Grant secret = g;
        secret.encrypted = true;
        emit r.radio.decoder(a)->granted(secret);
        QVERIFY(!r.radio.follow(a).active);
        emit r.radio.decoder(a)->granted(g);
        QVERIFY(r.radio.follow(a).active);
        if (controlStays) {
            QTRY_VERIFY(r.live(a));
        } else {
            QTRY_VERIFY(r.is(a, St::Waiting));
        }
        // nothing is heard there: back after a few seconds
        QTRY_VERIFY_WITH_TIMEOUT(!r.radio.follow(a).active, 7000);
        QTRY_VERIFY(r.live(a));
        QCOMPARE(r.radio.follow(a).calls, 1);
        QCOMPARE(r.radio.follow(a).call.target, 3101u);   // the last call stays on show
        if (dongles == 2)
            QTRY_COMPARE(r.arb.sessionCount(), 1);
    }

    // A dongle chosen for the calls gets all of them, also those beside the
    // control channel, which stays where it is; it is kept between calls.
    void followsCallsWithChosenDongle()
    {
        Rig r(2);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        const QString control = r.radio.status(a).device;
        QString other;
        for (const device::DongleInfo& d : r.ctl.devices())
            if (d.id != control)
                other = d.id;
        r.radio.chooseFollowDevice(a, other);
        QCOMPARE(r.arb.sessionCount(), 1);   // not following yet
        r.radio.setFollow(a, true);
        QTRY_COMPARE(r.arb.sessionCount(), 2);
        for (const double hz : {460.6375e6, 453.2e6}) {
            decode::P25Grant g;
            g.freqHz = qint64(hz);
            g.target = 3101;
            emit r.radio.decoder(a)->granted(g);
            QVERIFY(r.radio.follow(a).received);
            QCOMPARE(r.radio.follow(a).device, other);
            QVERIFY(r.live(a));
            QCOMPARE(r.radio.status(a).device, control);
            QTRY_VERIFY_WITH_TIMEOUT(!r.radio.follow(a).active, 7000);
            QCOMPARE(r.arb.sessionCount(), 2);
        }
        // the control channel's own dongle for the calls: it moves to the other one
        r.radio.chooseFollowDevice(a, control);
        QTRY_VERIFY(r.live(a) && r.radio.status(a).device == other);
        r.radio.setFollow(a, false);
        QTRY_COMPARE(r.arb.sessionCount(), 1);
        QVERIFY(r.live(a));
    }

    // With only one dongle, choosing it for the calls is the same as not choosing.
    void followsCallsWithTheOnlyDongle()
    {
        Rig r(1);
        const quint64 a = r.radio.open(460.45e6, Mode::Nfm);
        QTRY_VERIFY(r.live(a));
        r.radio.chooseFollowDevice(a, r.radio.status(a).device);
        r.radio.setFollow(a, true);
        decode::P25Grant g;
        g.freqHz = qint64(453.2e6);
        g.target = 3101;
        emit r.radio.decoder(a)->granted(g);
        QVERIFY(r.radio.follow(a).received);
        QTRY_VERIFY(r.is(a, St::Waiting));
        QTRY_VERIFY_WITH_TIMEOUT(!r.radio.follow(a).active, 7000);
        QTRY_VERIFY(r.live(a));
    }
};

QTEST_GUILESS_MAIN(TestRadio)
#include "test_radio.moc"
