// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/lora_rx.h"

#include <algorithm>
#include <cstdio>
#include <cmath>

namespace sdrint::lora {

using dsp::cf;

namespace {
int circDist(int a, int b, int n)
{
    const int d = ((a - b) % n + n) % n;
    return std::min(d, n - d);
}
double wrapHalf(double x, double n)   // to (-n/2, n/2]
{
    x = std::fmod(x, n);
    if (x > n / 2)
        x -= n;
    if (x <= -n / 2)
        x += n;
    return x;
}
} // namespace

LoraReceiver::LoraReceiver(const LoraRxConfig& cfg) { configure(cfg); }

void LoraReceiver::configure(const LoraRxConfig& cfg)
{
    m_cfg = cfg;
    m_n = 1 << cfg.sf;
    m_params.sf = cfg.sf;
    m_params.ldro = autoLdro(cfg.sf, cfg.bandwidth);
    m_os = std::max(1, int(std::lround(cfg.inputRate / cfg.bandwidth)));
    m_symFine = double(m_n) * m_os;
    // offsetHz = hardware centre - monitored frequency: mix the channel to 0 Hz
    m_nco.setFrequency(cfg.offsetHz, cfg.inputRate);
    m_nco.reset();
    // channel filter, kept at the input rate so symbols can be picked with
    // quarter-chip (or finer) timing
    m_fir.configure(dsp::designLowpass(std::max(31, (8 * m_os) | 1), cfg.bandwidth * 0.55, cfg.inputRate), 1);
    m_fft = std::make_unique<dsp::Fft>(m_n);
    m_up.resize(size_t(m_n));
    for (int k = 0; k < m_n; ++k) {
        const double ph = 2.0 * M_PI * (double(k) * k / (2.0 * m_n) - 0.5 * k);
        m_up[size_t(k)] = cf(float(std::cos(ph)), float(std::sin(ph)));
    }
    m_work.assign(size_t(m_n), cf());
    m_mag.assign(size_t(m_n), 0.f);
    m_buf.clear();
    m_base = 0;
    m_pos = 0;
    m_state = State::Search;
    m_run = 0;
    m_lastBin = -1;
    m_tap.setSource(QStringLiteral("mesh"));
    m_tap.setSampleRate(cfg.inputRate);
    m_tap.setCenter(cfg.carrierHz + cfg.offsetHz, 0, true);
    m_stats = {};
}

void LoraReceiver::processU8(const uint8_t* iq, size_t bytes)
{
    size_t pairs = bytes / 2;
    constexpr size_t kBlock = 16384;
    if (m_in.size() < kBlock)
        m_in.resize(kBlock);
    while (pairs > 0) {
        const size_t n = std::min(pairs, kBlock);
        m_u8.convert(iq, n, m_in.data());
        processBlock(m_in.data(), n);
        iq += 2 * n;
        pairs -= n;
    }
}

void LoraReceiver::processComplex(const cf* x, size_t total)
{
    constexpr size_t kBlock = 16384;
    while (total > 0) {
        const size_t n = std::min(total, kBlock);
        processBlock(x, n);
        x += n;
        total -= n;
    }
}

void LoraReceiver::processBlock(const cf* x, size_t n)
{
    if (m_shifted.size() < n)
        m_shifted.resize(n);
    if (m_filtered.size() < n)
        m_filtered.resize(n);
    double p = 0;
    for (size_t i = 0; i < n; i += 4)
        p += double(std::norm(x[i]));
    m_powerAcc += p;
    m_powerCount += (n + 3) / 4;
    m_stats.samplesIn += n;
    m_tap.push(x, n);   // before the shift, which wraps the band's edge around
    m_nco.mix(x, m_shifted.data(), n);
    const size_t m = m_fir.process(m_shifted.data(), n, m_filtered.data());
    m_buf.insert(m_buf.end(), m_filtered.begin(), m_filtered.begin() + long(m));
    run();
    trim();
}

bool LoraReceiver::available(double pos) const
{
    const qint64 s0 = qint64(std::llround(pos));
    return s0 >= m_base && s0 + qint64(m_n - 1) * m_os < end();
}

LoraReceiver::Peak LoraReceiver::dechirp(double pos, bool down, double cfoBins)
{
    const int n = m_n;
    const qint64 s0 = qint64(std::llround(pos));
    const cf* x = m_buf.data() + (s0 - m_base);
    // picking samples d chips late moves an upchirp up (a downchirp down) by
    // d bins: fold that into the frequency correction
    const double d = (double(s0) - pos) / m_os;
    const double corr = cfoBins + (down ? -d : d);
    // phase referenced to the absolute chip index, so a residual offset shows
    // up as a steady phase advance from symbol to symbol
    const double w = -2.0 * M_PI * corr / n;
    const double ph = std::fmod(w * (double(s0) / m_os), 2.0 * M_PI);
    cf rot(float(std::cos(ph)), float(std::sin(ph)));
    const cf step(float(std::cos(w)), float(std::sin(w)));
    for (int k = 0; k < n; ++k) {
        const cf ref = down ? m_up[size_t(k)] : std::conj(m_up[size_t(k)]);
        m_work[size_t(k)] = x[size_t(k) * size_t(m_os)] * ref * rot;
        rot *= step;
    }
    m_fft->forward(m_work.data());
    double sum = 0;
    int best = 0;
    for (int k = 0; k < n; ++k) {
        m_mag[size_t(k)] = std::norm(m_work[size_t(k)]);
        sum += m_mag[size_t(k)];
        if (m_mag[size_t(k)] > m_mag[size_t(best)])
            best = k;
    }
    Peak p;
    p.bin = best;
    p.mag = m_mag[size_t(best)];
    p.ratio = float(p.mag / std::max(1e-20, (sum - p.mag) / (n - 1)));
    p.value = m_work[0];
    // sub-bin peak position (parabola through the magnitudes)
    const double a = std::sqrt(m_mag[size_t((best - 1 + n) % n)]);
    const double b = std::sqrt(m_mag[size_t(best)]);
    const double c = std::sqrt(m_mag[size_t((best + 1) % n)]);
    const double den = a - 2 * b + c;
    const double delta = std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
    p.fracBin = best + std::clamp(delta, -0.5, 0.5);
    return p;
}

void LoraReceiver::run()
{
    const float thr = float(2.0 * std::log(double(m_n)) + 6.0);
    const int n = m_n;
    const qint64 hop = qint64(m_symFine);
    for (;;) {
        if (m_state == State::Decode) {
            tryDecode();
            if (m_state == State::Decode)
                return;
            continue;
        }
        if (m_pos < m_base)
            m_pos = m_base;
        if (!available(double(m_pos)))
            return;
        if (m_state == State::Search) {
            const Peak p = dechirp(double(m_pos), false);
            if (p.ratio > thr) {
                if (m_lastBin >= 0 && circDist(p.bin, m_lastBin, n) <= 1)
                    ++m_run;
                else
                    m_run = 1;
                m_lastBin = p.bin;
            } else {
                m_run = 0;
                m_lastBin = -1;
            }
            if (m_run >= m_cfg.minPreamble) {
                ++m_stats.preambles;
                m_kUp = p.bin;
                m_fUp = p.fracBin;
                m_state = State::SeekSfd;
                m_seek = 0;
            }
            m_pos += hop;
        } else {   // SeekSfd
            const Peak u = dechirp(double(m_pos), false);
            const Peak d = dechirp(double(m_pos), true);
            if (d.ratio > thr && d.mag > 2.0f * u.mag) {
                // the SFD may start after this window: wait until the next
                // symbols are buffered before choosing the frame start
                if (!available(double(m_pos) + 2.5 * m_symFine))
                    return;
                if (synchronize(double(m_pos), m_fUp, d.fracBin)) {
                    startDecode();
                    continue;
                }
                m_state = State::Search;
                m_run = 0;
                m_lastBin = -1;
                m_pos += hop;
                continue;
            }
            if (u.ratio > thr && circDist(u.bin, m_kUp, n) <= 1)
                m_fUp = u.fracBin;   // still in the preamble: keep the latest estimate
            m_pos += hop;
            if (++m_seek > 80) {
                m_state = State::Search;
                m_run = 0;
                m_lastBin = -1;
            }
        }
    }
}

bool LoraReceiver::synchronize(double wd, double fUp, double fDown)
{
    const double n = m_n;
    const double os = m_os;
    const double sym = m_symFine;
    const float thr = float(2.0 * std::log(n) + 6.0);
    // dechirped upchirp: bin = tau + f; dechirped downchirp: bin = f - tau (chips)
    double tau = wrapHalf(fUp - fDown, n) / 2.0;
    double f = wrapHalf(fUp - tau, n);
    if (std::fabs(f) > n / 4) {   // resolve the n/2 ambiguity: |CFO| < BW/4
        tau = wrapHalf(tau + n / 2, n);
        f = wrapHalf(f - n / 2, n);
    }
    // symbol boundaries are at wd - tau + k*n chips. The window at wd is
    // (mostly) inside the SFD; the SFD starts at the first boundary whose
    // symbol is a downchirp while the symbol before it (sync word) is not.
    const double s0 = wd - std::fmod(tau + n, n) * os;
    double s = s0;
    bool found = false;
    for (int k = -1; k <= 1 && !found; ++k) {
        const double cand = s0 + k * sym;
        if (!available(cand - sym) || !available(cand))
            continue;
        const Peak d = dechirp(cand, true, f);
        const Peak u = dechirp(cand, false, f);
        const Peak pd = dechirp(cand - sym, true, f);
        const Peak pu = dechirp(cand - sym, false, f);
        if (d.ratio > thr && d.mag > u.mag && pu.mag > pd.mag) {
            s = cand;
            found = true;
        }
    }
    if (!found)
        return false;
    // sync word: two upchirps right before the SFD, each a nibble times 8
    m_syncSeen = -1;
    if (available(s - 2 * sym)) {
        const Peak a = dechirp(s - 2 * sym, false, f);
        const Peak b = dechirp(s - sym, false, f);
        auto nibble = [this](int bin) { return int(std::lround(double((bin + m_n) % m_n) / 8.0)) & 0xF; };
        m_syncSeen = (nibble(a.bin) << 4) | nibble(b.bin);
        if (m_cfg.syncWord >= 0) {
            const int e1 = ((m_cfg.syncWord >> 4) & 0xF) * 8, e2 = (m_cfg.syncWord & 0xF) * 8;
            if (circDist(a.bin, e1, m_n) > 2 || circDist(b.bin, e2, m_n) > 2)
                return false;
        }
    } else if (m_cfg.syncWord >= 0) {
        return false;
    }
    // fine frequency offset from the phase advance across preamble symbols
    cf acc(0, 0), later;
    bool have = false;
    for (int j = 3; j <= 8; ++j) {
        if (!available(s - j * sym))
            break;
        const cf v = dechirp(s - j * sym, false, f).value;
        if (have)
            acc += later * std::conj(v);
        later = v;
        have = true;
    }
    if (std::abs(acc) > 0)
        f += std::arg(acc) / (2.0 * M_PI);
    // residual timing: the sub-chip shift of the symbol grid that puts the
    // most preamble energy exactly into bin 0
    double bestShift = 0, bestEnergy = -1;
    for (int step = -16; step <= 16; ++step) {
        const double beta = step * 0.0625 * os;   // in input samples
        double e = 0;
        int cnt = 0;
        for (int j = 3; j <= 6; ++j) {
            if (!available(s + beta - j * sym))
                break;
            dechirp(s + beta - j * sym, false, f);
            e += m_mag[0];
            ++cnt;
        }
        if (cnt > 0 && e > bestEnergy) {
            bestEnergy = e;
            bestShift = beta;
        }
    }
    s += bestShift;
    m_cfoBins = f;
    const double cfoHz = f * m_cfg.bandwidth / n;
    // the transmitter's chip clock drifts with its carrier
    m_symLen = sym * (1.0 - cfoHz / m_cfg.carrierHz);
    m_dataStart = s + 2.25 * m_symLen;
    return true;
}

void LoraReceiver::startDecode()
{
    m_state = State::Decode;
    m_raw.clear();
    m_needSymbols = 8;
    m_sigAcc = m_noiseAcc = 0;
    m_sigCount = 0;
}

void LoraReceiver::tryDecode()
{
    const int n = m_n;
    while (int(m_raw.size()) < m_needSymbols) {
        const double pos = m_dataStart + double(m_raw.size()) * m_symLen;
        if (std::llround(pos) < m_base) {   // should not happen; give up on this packet
            m_state = State::Search;
            return;
        }
        if (!available(pos))
            return;   // wait for more samples
        const Peak p = dechirp(pos, false, m_cfoBins);
        m_raw.push_back(p.bin);
        m_sigAcc += p.mag;
        m_noiseAcc += p.mag / std::max(1.0f, p.ratio);
        ++m_sigCount;
        if (m_raw.size() == 8) {
            const LoraHeader h = decodeHeader(m_raw, m_params.sf, nullptr);
            if (!h.valid) {
                ++m_stats.badHeaders;
                m_state = State::Search;
                m_run = 0;
                m_lastBin = -1;
                m_pos = qint64(std::llround(m_dataStart));
                return;
            }
            m_needSymbols = 8 + payloadSymbolCount(h, m_params);
        }
    }
    const auto frame = decodeFrame(m_raw, m_params);
    m_state = State::Search;
    m_run = 0;
    m_lastBin = -1;
    m_pos = qint64(std::llround(m_dataStart + double(m_needSymbols) * m_symLen));
    if (!frame) {
        ++m_stats.badHeaders;
        return;
    }
    if (!frame->crcOk) {
        ++m_stats.badCrc;
        return;
    }
    ++m_stats.packets;
    LoraPacket pkt;
    pkt.frame = *frame;
    pkt.cfoHz = m_cfoBins * m_cfg.bandwidth / n;
    const double sig = m_sigAcc / std::max(1, m_sigCount);      // (n*A)^2
    const double noise = m_noiseAcc / std::max(1, m_sigCount);  // n*sigma^2
    const double a2 = sig / (double(n) * n);
    const double s2 = std::max(1e-20, noise / n);
    pkt.rssiDb = 10.0 * std::log10(a2 + 1e-20);
    pkt.noiseDb = 10.0 * std::log10(s2);
    pkt.snrDb = 10.0 * std::log10(a2 / s2 + 1e-20);
    pkt.sampleIndex = quint64(std::max(0.0, m_dataStart));
    pkt.syncWord = m_syncSeen;
    if (m_cb)
        m_cb(pkt);
}

void LoraReceiver::trim()
{
    const qint64 keepBack = qint64(14.0 * m_symFine);   // preamble look-back for synchronisation
    const qint64 ref = m_state == State::Decode ? qint64(m_dataStart - 3 * m_symFine) : m_pos;
    const qint64 from = std::max(ref - keepBack, m_base);
    if (from - m_base > 1 << 20) {
        m_buf.erase(m_buf.begin(), m_buf.begin() + long(from - m_base));
        m_base = from;
    }
}

double LoraReceiver::takeSignalLevelDbfs()
{
    if (m_powerCount == 0)
        return -120.0;
    const double mean = m_powerAcc / double(m_powerCount);
    m_powerAcc = 0;
    m_powerCount = 0;
    return 10.0 * std::log10(mean + 1e-12);
}

} // namespace sdrint::lora
