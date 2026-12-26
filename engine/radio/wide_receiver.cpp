// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/wide_receiver.h"

#include <QDateTime>
#include <algorithm>
#include <cmath>

namespace sdrint::radio {

namespace {
constexpr int kFftSize = 4096;      // 500 Hz bins at 2.048 MHz
constexpr int kFilterTaps = 1025;
constexpr double kSettleMs = 30;    // after a retune: what is still on its way over USB is from the old frequency
constexpr double kDecisionMs = 30;
constexpr int kPcmChunk = 640;      // 20 ms
constexpr float kGateDb = 2.6f;     // decoders are fed from this level on (weaker than any useful squelch) ...
constexpr double kGateHangMs = 2000;   // ... and this long afterwards, so they finish what they have begun
constexpr size_t kPreroll = 8;      // 160 ms

qint64 wallMs() { return QDateTime::currentMSecsSinceEpoch(); }
} // namespace

WideReceiver::WideReceiver(const QString& spectrumName, QObject* parent) : QObject(parent), m_name(spectrumName)
{
    qRegisterMetaType<SweepChunk>();
    qRegisterMetaType<decode::TapPtr>();
    qRegisterMetaType<LoraDetection>();
    m_rtThread = std::thread([this] { retuneLoop(); });
    m_loraThread = std::thread([this] { loraLoop(); });
}

WideReceiver::~WideReceiver()
{
    {
        std::lock_guard<std::mutex> l(m_loraMutex);
        m_loraQuit = true;
    }
    m_loraCv.notify_all();
    m_loraThread.join();
    {
        std::lock_guard<std::mutex> l(m_rtReqMutex);
        m_rtQuit = true;
    }
    m_rtCv.notify_all();
    m_rtThread.join();
}

void WideReceiver::setChannels(const QList<Vfo>& vfos, double centerHz)
{
    QMutexLocker l(&m_ctl);
    m_reqVfos = vfos;
    m_reqCenter = centerHz;
    m_reqSweep = SweepPlan();
    ++m_reqSerial;
}

void WideReceiver::setSweep(const SweepPlan& plan)
{
    QMutexLocker l(&m_ctl);
    m_reqVfos.clear();
    m_reqSweep = plan;
    m_reqCenter = plan.centersHz.value(0);
    ++m_reqSerial;
}

QHash<quint64, VfoState> WideReceiver::states() const
{
    QMutexLocker l(&m_snapMutex);
    return m_snap;
}

// ------------------------------------------------------------ retuning

void WideReceiver::attachRetuner(std::function<bool(uint32_t)> fn)
{
    std::lock_guard<std::mutex> l(m_rtFnMutex);
    m_retuner = std::move(fn);
}

void WideReceiver::retuneLoop()
{
    quint64 done = 0;
    for (;;) {
        uint32_t hz = 0;
        quint64 gen = 0;
        {
            std::unique_lock<std::mutex> l(m_rtReqMutex);
            m_rtCv.wait(l, [&] { return m_rtQuit || m_rtReqGen != done; });
            if (m_rtQuit)
                return;
            hz = m_rtReqHz;
            gen = m_rtReqGen;
        }
        {
            std::lock_guard<std::mutex> l(m_rtFnMutex);
            if (m_retuner)
                m_retuner(hz);
        }
        done = gen;
        m_rtDoneGen.store(gen);
    }
}

void WideReceiver::tune(double hz)
{
    if (!m_tuning && std::fabs(hz - m_center) < 0.5)
        return;
    m_wantCenter = hz;
    m_tuning = true;
    {
        std::lock_guard<std::mutex> l(m_rtReqMutex);
        m_rtReqHz = uint32_t(std::llround(hz));
        m_wantGen = ++m_rtReqGen;
    }
    m_rtCv.notify_all();
}

// ------------------------------------------------------------ stream

void WideReceiver::onStreamStart(const device::TuneConfig& cfg)
{
    m_rate = cfg.sampleRate;
    m_center = m_wantCenter = cfg.centerHz;
    {
        std::lock_guard<std::mutex> l(m_rtReqMutex);
        m_wantGen = m_rtReqGen;
    }
    m_tuning = false;
    m_settle = size_t(kSettleMs * m_rate / 1000);
    m_ms = m_nextDecision = m_nextRow = 0;
    m_dcI = m_dcQ = 0;
    m_ch.configure(m_rate, kFftSize, kFilterTaps);
    m_pAcc.assign(kFftSize, 0.f);
    m_rowAcc.assign(kFftSize, 0.f);
    m_pCount = m_rowCount = 0;
    m_chans.clear();
    m_sweep = SweepPlan();
    m_serial = 0;   // take the channels over again
    m_streaming.store(true);
}

void WideReceiver::onStreamStop()
{
    for (auto& c : m_chans)
        flushAudio(*c);
    m_chans.clear();
    m_streaming.store(false);
    publish();
}

void WideReceiver::onSamples(const uint8_t* iq, size_t bytes)
{
    const size_t n = bytes / 2;
    m_buf.resize(n);
    m_u8.convert(iq, n, m_buf.data());
    processComplex(m_buf.data(), n);
}

void WideReceiver::clearPower()
{
    std::fill(m_pAcc.begin(), m_pAcc.end(), 0.f);
    std::fill(m_rowAcc.begin(), m_rowAcc.end(), 0.f);
    m_pCount = m_rowCount = 0;
}

void WideReceiver::processComplex(dsp::cf* x, size_t n)
{
    applyControl();
    const double msPerSample = 1000.0 / m_rate;
    if (m_tuning) {
        if (m_rtDoneGen.load() != m_wantGen) {   // still retuning: these samples are from before
            m_ms += double(n) * msPerSample;
            return;
        }
        m_tuning = false;
        m_center = m_wantCenter;
        m_pubCenter.store(m_center);
        m_settle = size_t(kSettleMs / msPerSample);
        m_ch.reset();
        clearPower();
        m_loraBuf.clear();   // from the frequency before
        m_loraSkip = size_t(0.010 * m_rate);
        m_nextDecision = m_ms + kSettleMs + kDecisionMs;
        for (auto& c : m_chans)
            configure(*c);   // its place in the band changed
        m_stepEnd = m_ms + kSettleMs + m_sweep.dwellMs;
    }
    if (m_settle) {
        const size_t drop = std::min(n, m_settle);
        m_settle -= drop;
        m_ms += double(drop) * msPerSample;
        x += drop;
        n -= drop;
    }
    // DC removal: every RTL-SDR has a spike at its centre frequency. The slow
    // mean (about 30 ms) is followed in short blocks, which vectorises.
    constexpr size_t kDcBlock = 512;
    for (size_t at = 0; at < n; at += kDcBlock) {
        const size_t len = std::min(kDcBlock, n - at);
        float* f = reinterpret_cast<float*>(x + at);
        float si = 0, sq = 0;
        for (size_t i = 0; i < len; ++i) {
            si += f[2 * i];
            sq += f[2 * i + 1];
        }
        const float a = float(std::min(1.0, double(len) / (0.03 * m_rate)));
        m_dcI += a * (si / float(len) - m_dcI);
        m_dcQ += a * (sq / float(len) - m_dcQ);
        const float di = m_dcI, dq = m_dcQ;
        for (size_t i = 0; i < len; ++i) {
            f[2 * i] -= di;
            f[2 * i + 1] -= dq;
        }
    }
    // a sweep step in a LoRa band: its samples for the LoRa search
    // (after 10 ms more than the settling: a LoRa find from the frequency
    // before would be put at the wrong place)
    if (n && !m_sweep.centersHz.isEmpty() && m_loraOn.load(std::memory_order_relaxed)
        && overlapsLoraBand(m_center - m_rate / 2, m_center + m_rate / 2)) {
        const size_t skip = std::min(n, m_loraSkip);
        m_loraSkip -= skip;
        const size_t room = size_t(0.08 * m_rate) - std::min(m_loraBuf.size(), size_t(0.08 * m_rate));
        m_loraBuf.insert(m_loraBuf.end(), x + skip, x + skip + std::min(n - skip, room));
    }
    if (n)
        m_ch.push(x, n, [this] { onBlock(); });
}

void WideReceiver::loraLoop()
{
    std::unique_ptr<LoraScanner> scanner;
    std::vector<dsp::cf> job;
    for (;;) {
        double center = 0, rate = 0;
        quint64 serial = 0;
        {
            std::unique_lock<std::mutex> l(m_loraMutex);
            m_loraCv.wait(l, [this] { return m_loraQuit || m_loraJobReady; });
            if (m_loraQuit)
                return;
            job.swap(m_loraJob);
            center = m_loraJobCenter;
            rate = m_loraJobRate;
            serial = m_loraJobSerial;
            m_loraJobReady = false;
        }
        if (!scanner || scanner->sampleRate() != rate)
            scanner = std::make_unique<LoraScanner>(rate);
        for (const LoraDetection& d : scanner->scan(job.data(), job.size(), center))
            emit loraFound(serial, d);
    }
}

void WideReceiver::applyControl()
{
    QList<Vfo> vfos;
    double center = 0;
    SweepPlan sweep;
    {
        QMutexLocker l(&m_ctl);
        if (m_reqSerial == m_serial)
            return;
        m_serial = m_reqSerial;
        vfos = m_reqVfos;
        center = m_reqCenter;
        sweep = m_reqSweep;
    }
    m_sweep = sweep;
    if (!m_sweep.centersHz.isEmpty()) {
        for (auto& c : m_chans)
            flushAudio(*c);
        m_chans.clear();
        m_step = 0;
        clearPower();
        m_stepEnd = m_ms + m_sweep.dwellMs;
        tune(m_sweep.centersHz[0]);
        publish();
        return;
    }
    std::vector<std::unique_ptr<Chan>> next;
    for (const Vfo& v : vfos) {
        std::unique_ptr<Chan> c;
        for (auto& old : m_chans)
            if (old && old->v.id == v.id)
                c = std::move(old);
        if (!c)
            c = std::make_unique<Chan>();
        const bool same = c->v.freqHz == v.freqHz && c->v.mode == v.mode;
        if (!same) {
            flushAudio(*c);
            c->st = VfoState();
        }
        c->v = v;
        if (!same || center != m_center)
            configure(*c);
        next.push_back(std::move(c));
    }
    for (auto& old : m_chans)
        if (old)
            flushAudio(*old);
    m_chans = std::move(next);
    if (center > 0)
        tune(center);
    publish();
}

void WideReceiver::configure(Chan& c)
{
    const double off = c.v.freqHz - m_center;
    c.tapBlock.reset();
    c.preroll.clear();
    if (std::fabs(off) > m_rate / 2)
        return;   // before a retune
    const bool wfm = c.v.mode == Mode::Wfm;
    c.ach.configure(m_ch, off, halfBandwidthHz(c.v.mode), wfm ? 8 : 64);   // 256 kHz or 32 kHz
    c.disc.configure(c.ach.outputRate(), wfm ? 75000 : 4000);
    c.lp.configure(dsp::designLowpass(63, wfm ? 15000 : 3400, c.ach.outputRate()));
    c.hp1.highpass(300, c.ach.outputRate(), 0.5412);   // Butterworth, 4th order: no CTCSS tones
    c.hp2.highpass(300, c.ach.outputRate(), 1.3066);
    c.deemph = c.amLevel = 0;
    c.decimPhase = 0;
    c.tapWide = wfm || decode::inIsmBand(c.v.freqHz);
    c.narrow.configure(m_ch, off, 12000, int(m_rate / decode::TapBlock::kNarrowRate));
    c.wide.configure(m_ch, off, 110000, int(m_rate / decode::TapBlock::kWideRate));
}

// ------------------------------------------------------------ blocks

void WideReceiver::onBlock()
{
    m_ms += double(m_ch.hop()) * 1000.0 / m_rate;
    if (m_tuning)
        return;   // the rest of these samples is from before the hop
    m_pubBlocks.store(++m_blocks, std::memory_order_relaxed);
    const bool sweeping = !m_sweep.centersHz.isEmpty();
    if (sweeping || (m_blocks & 1) == 0) {
        // Hann window, as a convolution of the bins: X[k]/2 - (X[k-1] + X[k+1])/4
        const float* s = reinterpret_cast<const float*>(m_ch.spectrum().data());
        float* acc = m_pAcc.data();
        constexpr float norm = 4.0f / (float(kFftSize) * float(kFftSize));   // 1 / (sum of the window)^2
        for (int k = 1; k < kFftSize - 1; ++k) {
            const float re = 0.5f * s[2 * k] - 0.25f * (s[2 * k - 2] + s[2 * k + 2]);
            const float im = 0.5f * s[2 * k + 1] - 0.25f * (s[2 * k - 1] + s[2 * k + 3]);
            acc[k] += (re * re + im * im) * norm;
        }
        acc[0] += acc[1] / float(m_pCount + 1);   // DC and the band's edge: never looked at
        ++m_pCount;
    }
    if (sweeping) {
        if (m_ms >= m_stepEnd && m_pCount >= 8)
            sweepStep();
        return;
    }
    for (auto& c : m_chans) {
        if (std::fabs(c->v.freqHz - m_center) > m_rate / 2 || c->ach.samplesPerBlock() == 0)
            continue;
        if (c->v.audio && (c->st.open || !c->v.squelch))
            demodulate(*c);
        if (c->v.tap)
            tap(*c);
    }
    if (m_ms >= m_nextDecision && m_pCount >= 3) {
        decide();
        m_nextDecision = m_ms + kDecisionMs;
    }
    if (m_ms >= m_nextRow && m_rowCount > 0) {
        emitRow();
        m_nextRow = m_ms + 1000.0 / std::max(1, m_rowsPerSecond.load(std::memory_order_relaxed));
    }
}

// Squelch: a channel's power against the band's noise floor (the median bin).
void WideReceiver::decide()
{
    const double binHz = m_rate / kFftSize;
    const int edge = int(kUsableHalfHz / binHz);
    m_tmp.clear();
    m_tmp.insert(m_tmp.end(), m_pAcc.begin() + 4, m_pAcc.begin() + edge);
    m_tmp.insert(m_tmp.end(), m_pAcc.end() - edge, m_pAcc.end() - 4);
    std::nth_element(m_tmp.begin(), m_tmp.begin() + long(m_tmp.size() / 2), m_tmp.end());
    const double floor = std::max(1e-30, double(m_tmp[m_tmp.size() / 2]));
    const qint64 now = wallMs();
    for (auto& c : m_chans) {
        const double off = c->v.freqHz - m_center;
        if (std::fabs(off) > m_rate / 2)
            continue;
        const long k0 = std::lround(off / binHz);
        const long w = std::max(1L, std::lround(halfBandwidthHz(c->v.mode) * 0.6 / binHz));
        double sum = 0;
        for (long k = k0 - w; k <= k0 + w; ++k)
            sum += m_pAcc[size_t((k % kFftSize + kFftSize) % kFftSize)];
        VfoState& st = c->st;
        st.snrDb = float(10 * std::log10(sum / double(2 * w + 1) / floor + 1e-12));
        const bool was = st.open;
        st.open = st.snrDb > (was ? c->v.squelchDb - 3 : c->v.squelchDb);
        if (st.open) {
            st.hits += !was;
            st.lastOpenMs = now;
        } else if (was) {
            flushAudio(*c);
        }
        if (st.snrDb > kGateDb || st.open)
            c->gateUntil = m_ms + kGateHangMs;
    }
    for (int k = 0; k < kFftSize; ++k)
        m_rowAcc[size_t(k)] += m_pAcc[size_t(k)];
    m_rowCount += m_pCount;
    std::fill(m_pAcc.begin(), m_pAcc.end(), 0.f);
    m_pCount = 0;
    publish();
}

void WideReceiver::publish()
{
    QMutexLocker l(&m_snapMutex);
    m_snap.clear();
    for (const auto& c : m_chans)
        m_snap.insert(c->v.id, c->st);
    m_pubCenter.store(m_center);
}

// ------------------------------------------------------------ sweep

void WideReceiver::sweepStep()
{
    SweepChunk chunk;
    chunk.serial = m_sweep.serial;
    chunk.step = m_step;
    chunk.steps = int(m_sweep.centersHz.size());
    chunk.centerHz = m_center;
    chunk.binHz = m_rate / kFftSize;
    const int half = int(kUsableHalfHz / chunk.binHz);
    const float fill = 0.5f * (m_pAcc[5] + m_pAcc[kFftSize - 5]);   // what is left of the DC spike
    for (int k = -4; k <= 4; ++k)
        m_pAcc[size_t((k + kFftSize) % kFftSize)] = fill;
    const float inv = 1.0f / float(m_pCount);
    chunk.db.resize(2 * half);
    for (int i = 0; i < 2 * half; ++i)
        chunk.db[i] = 10.0f * std::log10(m_pAcc[size_t((i - half + kFftSize) % kFftSize)] * inv + 1e-20f);
    emit swept(chunk);
    if (m_loraBuf.size() >= size_t(0.02 * m_rate)) {
        std::lock_guard<std::mutex> l(m_loraMutex);
        if (!m_loraJobReady) {   // else it is still busy with the one before: this step is skipped
            m_loraJob.swap(m_loraBuf);
            m_loraJobCenter = m_center;
            m_loraJobRate = m_rate;
            m_loraJobSerial = m_sweep.serial;
            m_loraJobReady = true;
            m_loraCv.notify_one();
        }
    }
    m_loraBuf.clear();
    m_step = (m_step + 1) % chunk.steps;
    std::fill(m_pAcc.begin(), m_pAcc.end(), 0.f);
    m_pCount = 0;
    m_stepEnd = m_ms + m_sweep.dwellMs;
    tune(m_sweep.centersHz[m_step]);
}

// ------------------------------------------------------------ audio

// RBJ cookbook high-pass
void WideReceiver::Biquad::highpass(double fc, double fs, double q)
{
    const double w0 = 2 * M_PI * fc / fs, cw = std::cos(w0), alpha = std::sin(w0) / (2 * q);
    const double a0 = 1 + alpha;
    b0 = float((1 + cw) / 2 / a0);
    b1 = float(-(1 + cw) / a0);
    b2 = b0;
    a1 = float(-2 * cw / a0);
    a2 = float((1 - alpha) / a0);
    z1 = z2 = 0;
}

void WideReceiver::demodulate(Chan& c)
{
    const size_t n = size_t(c.ach.samplesPerBlock());
    m_abuf.resize(n);
    m_dbuf.resize(n);
    c.ach.extract(m_ch, m_abuf.data());
    auto out = [&c](float v) { c.pcm.push_back(int16_t(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); };
    if (c.v.mode == Mode::Am) {
        // the envelope relative to the carrier: level does not matter
        for (size_t i = 0; i < n; ++i) {
            const float a = std::abs(m_abuf[i]);
            c.amLevel += (c.amLevel == 0 ? 1.f : 0.001f) * (a - c.amLevel);
            out(c.hp2.step(c.hp1.step(c.lp.step((a - c.amLevel) / (c.amLevel + 1e-6f)))) * 0.6f);
        }
    } else if (c.v.mode == Mode::Wfm) {
        // 15 kHz low-pass at 256 kHz, every 8th sample, 75 us de-emphasis
        c.disc.process(m_abuf.data(), n, m_dbuf.data());
        static const float a = float(1.0 - std::exp(-1.0 / (kAudioRate * 75e-6)));
        for (size_t i = 0; i < n; ++i) {
            const float y = c.lp.step(m_dbuf[i]);
            if (++c.decimPhase == 8) {
                c.decimPhase = 0;
                c.deemph += a * (y - c.deemph);
                out(c.deemph * 0.8f);
            }
        }
    } else {
        c.disc.process(m_abuf.data(), n, m_dbuf.data());
        for (size_t i = 0; i < n; ++i)
            out(c.hp2.step(c.hp1.step(c.lp.step(m_dbuf[i]))) * 0.5f);
    }
    if (c.pcm.size() >= size_t(kPcmChunk))
        flushAudio(c);
}

void WideReceiver::flushAudio(Chan& c)
{
    if (c.pcm.empty())
        return;
    const QByteArray pcm(reinterpret_cast<const char*>(c.pcm.data()), qsizetype(c.pcm.size() * sizeof(int16_t)));
    c.pcm.clear();
    emit audio(c.v.id, pcm);
}

// Samples for the decoders, in blocks of about 20 ms. With nothing on the
// channel they are not fed (and need no CPU time); what came just before a
// signal rose is kept, so its beginning is not lost.
void WideReceiver::tap(Chan& c)
{
    if (!c.tapBlock) {
        c.tapBlock = std::make_shared<decode::TapBlock>();
        c.tapBlock->freqHz = c.v.freqHz;
        c.tapBlock->wfm = c.v.mode == Mode::Wfm;
    }
    auto take = [this](dsp::OlsChannel& from, std::vector<dsp::cf>& to) {
        const size_t at = to.size();
        to.resize(at + size_t(from.samplesPerBlock()));
        from.extract(m_ch, to.data() + at);
    };
    if (c.v.mode != Mode::Wfm)
        take(c.narrow, c.tapBlock->narrow);
    if (c.tapWide)
        take(c.wide, c.tapBlock->wide);
    if (c.tapBlock->narrow.size() < 1280 && c.tapBlock->wide.size() < 5120)
        return;
    c.tapBlock->open = c.st.open;
    decode::TapPtr b = std::move(c.tapBlock);
    c.tapBlock.reset();
    // short bursts of remote controls hardly move the average: the ISM bands are always fed
    if (m_ms > c.gateUntil && !(c.tapWide && c.v.mode != Mode::Wfm)) {
        c.preroll.push_back(std::move(b));
        if (c.preroll.size() > kPreroll)
            c.preroll.pop_front();
        return;
    }
    for (const decode::TapPtr& p : c.preroll)
        emit tapped(c.v.id, p);
    c.preroll.clear();
    emit tapped(c.v.id, b);
}

// ------------------------------------------------------------ spectrum

void WideReceiver::emitRow()
{
    if (dsp::SpectrumBus* bus = m_bus.data()) {
        const double binHz = m_rate / kFftSize;
        // what is left of the DC spike: drawn as the noise beside it (channels are kept away from it)
        const float fill = 0.5f * (m_rowAcc[4] + m_rowAcc[kFftSize - 4]);
        for (int k = -3; k <= 3; ++k)
            m_rowAcc[size_t((k + kFftSize) % kFftSize)] = fill;
        m_rowAcc[kFftSize / 2] = m_rowAcc[kFftSize / 2 - 1];
        dsp::SpectrumRow row;
        row.source = m_name;
        row.db.resize(kFftSize);
        const float inv = 1.0f / float(m_rowCount);
        for (int i = 0; i < kFftSize; ++i)
            row.db[i] = 10.0f * std::log10(m_rowAcc[size_t((i + kFftSize / 2) % kFftSize)] * inv + 1e-20f);
        row.centerHz = m_center;
        row.sampleRateHz = kFftSize * binHz;
        row.tsMs = wallMs();
        row.fftsAveraged = m_rowCount;
        bus->offer(std::move(row));
    }
    std::fill(m_rowAcc.begin(), m_rowAcc.end(), 0.f);
    m_rowCount = 0;
}

} // namespace sdrint::radio
