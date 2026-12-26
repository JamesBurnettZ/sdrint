// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/lora_scan.h"

#include "lora/meshtastic.h"

#include <algorithm>
#include <cmath>

namespace sdrint::radio {

using cf = std::complex<float>;

namespace {
constexpr double kBandwidths[] = {62500, 125000, 250000, 500000};
constexpr double kUnit = 62500.0 * 62500.0 / 4096.0;   // the slowest rate: 62.5 kHz, SF12
constexpr int kPsdSize = 2048;                          // 1 kHz bins at 2.048 MHz
constexpr int kMaxWindows = 24;

int prevPow2(double v)
{
    int p = 1;
    while (p * 2 <= v)
        p *= 2;
    return p;
}

double nearestOnGrid(double hz, double first, double spacing, int count)
{
    const int n = std::clamp(int(std::lround((hz - first) / spacing)), 0, count - 1);
    return first + n * spacing;
}
} // namespace

bool inLoraBand(double hz)
{
    return (hz >= 433.05e6 && hz <= 434.79e6) || (hz >= 863e6 && hz <= 870e6) || (hz >= 902e6 && hz <= 928e6);
}

bool overlapsLoraBand(double lo, double hi)
{
    return (hi >= 433.05e6 && lo <= 434.79e6) || (hi >= 863e6 && lo <= 870e6) || (hi >= 902e6 && lo <= 928e6);
}

QString loraModulation(int sf, double bandwidth)
{
    return QStringLiteral("LoRa SF%1, %2 kHz").arg(sf).arg(bandwidth / 1e3);
}

QString loraPlan(double hz, double bw, int sf, double* snapped)
{
    // a transmitter's crystal (and the dongle's) may be some ppm off
    const double tol = bw <= 62500 ? 20000 : 25000;
    auto near = [&](double f) { return std::fabs(hz - f) <= tol; };
    auto found = [&](double f, const QString& name) {
        if (snapped)
            *snapped = f;
        return name;
    };
    // Meshtastic's default channel of each preset first: that is where most nodes are
    for (const lora::MeshPreset& p : lora::meshPresets()) {
        if (p.sf != sf || p.bandwidth != bw)
            continue;
        if (const double f = lora::meshDefaultFrequencyUs(p.name); near(f))
            return found(f, QStringLiteral("Meshtastic %1").arg(p.name));
        if (const double f = 869.525e6; near(f) && p.name == QLatin1String("LongFast"))   // EU 868
            return found(f, QStringLiteral("Meshtastic LongFast (EU)"));
    }
    if (bw == 62500 && near(910.525e6))
        return found(910.525e6, QStringLiteral("MeshCore"));
    if (bw == 62500 && near(869.618e6))
        return found(869.618e6, QStringLiteral("MeshCore (EU)"));
    // LoRaWAN US915: 64 uplinks of 125 kHz, 8 of 500 kHz, 8 downlinks of 500 kHz
    if (bw == 125000 && sf <= 10) {
        if (const double f = nearestOnGrid(hz, 902.3e6, 200e3, 64); near(f))
            return found(f, QStringLiteral("LoRaWAN uplink"));
    }
    if (bw == 500000) {
        if (const double f = nearestOnGrid(hz, 903.0e6, 1.6e6, 8); near(f) && sf == 8)
            return found(f, QStringLiteral("LoRaWAN uplink"));
        if (const double f = nearestOnGrid(hz, 923.3e6, 600e3, 8); near(f))
            return found(f, QStringLiteral("LoRaWAN downlink"));
    }
    // LoRaWAN EU868: 868.1, 868.3, 868.5 and 867.1 ... 867.9
    if (bw == 125000) {
        if (const double f = nearestOnGrid(hz, 867.1e6, 200e3, 8); near(f) && hz < 868.6e6 + tol)
            return found(f, QStringLiteral("LoRaWAN (EU)"));
    }
    // another Meshtastic channel of a preset with these settings
    for (const lora::MeshPreset& p : lora::meshPresets()) {
        if (p.sf != sf || p.bandwidth != bw || hz < 902e6 || hz > 928e6)
            continue;
        if (const double f = nearestOnGrid(hz, 902e6 + bw / 2, bw, int(26e6 / bw)); near(f))
            return found(f, QStringLiteral("Meshtastic %1, another channel").arg(p.name));
    }
    return {};
}

// One setting (bandwidth and SF): its chirp rate and a window of one symbol.
struct LoraScanner::Rate {
    double k = 0;                 // Hz/s
    double bw = 0;
    int sf = 0;
    int nfft = 0;
    std::vector<cf> down, up;     // dechirp (down) and the mirror test (up)
    std::unique_ptr<dsp::Fft> fft;
};

LoraScanner::LoraScanner(double fs) : m_fs(fs)
{
    // grouped by chirp rate, shortest symbol first
    for (int c = 1; c <= 11; ++c) {
        const double k = kUnit * double(1 << c);
        std::vector<std::unique_ptr<Rate>> group;
        for (double b : kBandwidths) {
            const double sf = std::log2(b * b / k);
            const int s = int(std::lround(sf));
            if (std::fabs(sf - s) > 1e-6 || s < 7 || s > 12)
                continue;
            const double symbol = double(1 << s) / b;
            if (symbol > 0.034)
                continue;   // 62.5 kHz SF12: 65 ms symbols do not fit in a sweep step
            auto r = std::make_unique<Rate>();
            r->k = k;
            r->bw = b;
            r->sf = s;
            r->nfft = std::max(256, prevPow2(fs * symbol));   // nearly a symbol: 98 % of it
            r->fft = std::make_unique<dsp::Fft>(r->nfft);
            r->down.resize(size_t(r->nfft));
            r->up.resize(size_t(r->nfft));
            for (int i = 0; i < r->nfft; ++i) {
                const double tau = (i - r->nfft / 2) / fs;
                const double ph = M_PI * k * tau * tau;
                r->down[size_t(i)] = cf(float(std::cos(ph)), float(-std::sin(ph)));
                r->up[size_t(i)] = std::conj(r->down[size_t(i)]);
            }
            group.push_back(std::move(r));
        }
        if (!group.empty())
            m_rates.push_back(std::move(group));
    }
    m_psdFft = std::make_unique<dsp::Fft>(kPsdSize);
    m_win.resize(kPsdSize);
    for (int i = 0; i < kPsdSize; ++i)
        m_win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * M_PI * i / kPsdSize));
}

LoraScanner::~LoraScanner() = default;

double LoraScanner::look(const Rate& r, const cf* x, const std::vector<cf>& ref, int* bin, double* mean)
{
    m_work.resize(size_t(r.nfft));
    for (int i = 0; i < r.nfft; ++i)
        m_work[size_t(i)] = x[i] * ref[size_t(i)];
    r.fft->forward(m_work.data());
    double sum = 0, best = -1;
    for (int i = 0; i < r.nfft; ++i) {
        const double p = std::norm(m_work[size_t(i)]);
        sum += p;
        if (p > best) {
            best = p;
            *bin = i;
        }
    }
    if (mean)
        *mean = sum / r.nfft;
    return sum > 0 ? best / (sum / r.nfft) : 0.0;
}

std::vector<LoraDetection> LoraScanner::scan(const cf* x, size_t n, double centerHz)
{
    struct Seen {
        size_t pos;
        double toneHz;   // from the centre
        double ratio;
    };
    std::vector<LoraDetection> found;
    if (n < size_t(kPsdSize))
        return found;
    for (const auto& group : m_rates) {
        // 1. Is there a chirp of this rate? Windows of the shortest symbol at
        //    this rate cover the step; a longer symbol fills them as well.
        const Rate& r = *group.front();
        if (n < size_t(r.nfft))
            continue;
        size_t stride = size_t(r.nfft);
        if ((n - r.nfft) / stride + 1 < 4)
            stride = size_t(r.nfft / 2);   // few windows fit: let them overlap
        size_t count = (n - r.nfft) / stride + 1;
        if (count > size_t(kMaxWindows)) {
            stride = (n - r.nfft) / (kMaxWindows - 1);
            count = kMaxWindows;
        }
        std::vector<Seen> seen;
        double best = 0;
        for (size_t w = 0; w < count; ++w) {
            const size_t pos = w * stride;
            int bin = 0, mirrorBin = 0;
            const double ratio = look(r, x + pos, r.down, &bin);
            if (ratio < kRatio)
                continue;
            // a carrier or voice looks alike both ways; a LoRa upchirp only one way
            if (look(r, x + pos, r.up, &mirrorBin) * 4 > ratio)
                continue;
            const int signedBin = bin < r.nfft / 2 ? bin : bin - r.nfft;
            seen.push_back({pos, signedBin * m_fs / r.nfft, ratio});
            best = std::max(best, ratio);
        }
        if (seen.size() < 2 && !(seen.size() == 1 && best >= 2 * kRatio))
            continue;

        // 2. Which setting of this rate? A window of the right symbol length
        //    that lines up with a symbol holds all of it: in one tone, or in
        //    two exactly one bandwidth apart when the symbol wrapped around
        //    from the top of the channel to its bottom. Shorter windows hold
        //    part of a symbol, longer ones parts of several: at most half.
        const Rate* pick = &r;
        if (group.size() > 1) {
            std::vector<Seen> top = seen;
            std::sort(top.begin(), top.end(), [](const Seen& a, const Seen& b) { return a.ratio > b.ratio; });
            top.resize(std::min<size_t>(top.size(), 2));
            double bestScore = -1;
            for (const auto& cand : group) {
                const Rate& c = *cand;
                if (n < size_t(c.nfft))
                    continue;
                const double wrap = c.bw * c.nfft / m_fs;   // bins
                double score = 0;
                for (const Seen& s : top) {
                    const double middle = double(s.pos) + r.nfft / 2.0;
                    for (int q = -4; q <= 4; ++q) {   // an eighth of a symbol apart: one lines up within 1/16
                        const double start = std::clamp(middle - c.nfft / 2.0 + q * c.nfft / 8.0, 0.0, double(n - c.nfft));
                        int bin = 0;
                        double mean = 0;
                        const double ratio = look(c, x + size_t(start), c.down, &bin, &mean);
                        double partner = 0;
                        for (int sign : {-1, 1})
                            for (int k = int(std::floor(wrap)) - 1; k <= int(std::ceil(wrap)) + 1; ++k)
                                partner = std::max(partner, double(std::norm(m_work[size_t(((bin + sign * k) % c.nfft + c.nfft) % c.nfft)])));
                        // the two parts of one symbol add up in amplitude (it is one
                        // continuous chirp): the whole symbol, wherever it wrapped
                        if (mean > 0) {
                            const double a = std::sqrt(ratio) + std::sqrt(partner / mean);
                            score = std::max(score, a * a);
                        }
                    }
                }
                if (score > bestScore) {
                    bestScore = score;
                    pick = &c;
                }
            }
        }

        // 3. Where in the band: the spectrum while it was there
        const size_t from = seen.front().pos, to = std::min(n, seen.back().pos + size_t(r.nfft));
        std::vector<float> psd(kPsdSize, 0.f);
        int segs = 0;
        for (size_t at = std::min(from, n - kPsdSize); at + kPsdSize <= n && (at < to || segs == 0); at += kPsdSize) {
            m_work.resize(kPsdSize);
            for (int i = 0; i < kPsdSize; ++i)
                m_work[size_t(i)] = x[at + size_t(i)] * m_win[size_t(i)];
            m_psdFft->forward(m_work.data());
            for (int i = 0; i < kPsdSize; ++i)
                psd[size_t((i + kPsdSize / 2) % kPsdSize)] += std::norm(m_work[size_t(i)]);   // lowest first
            ++segs;
        }
        const double binHz = m_fs / kPsdSize;
        const int edge = int(0.04 * kPsdSize);   // the band's edges are filtered away
        std::vector<float> sorted(psd.begin() + edge, psd.end() - edge);
        std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
        const double noise = std::max(1e-30f, sorted[sorted.size() / 2]);
        std::vector<double> sum(kPsdSize + 1, 0.0);   // running sum of the power above the noise
        for (int i = 0; i < kPsdSize; ++i)
            sum[size_t(i + 1)] = sum[size_t(i)] + (double(psd[size_t(i)]) - noise);
        auto binOf = [&](double hz) { return int(std::lround(hz / binHz)) + kPsdSize / 2; };
        // A window's tone is the chirp's frequency at its middle, or one
        // bandwidth from it when the symbol wrapped around nearer the middle:
        // every tone lies within 1.5 bandwidths of the channel's centre.
        double tmin = 1e18, tmax = -1e18;
        for (const Seen& s : seen) {
            tmin = std::min(tmin, s.toneHz);
            tmax = std::max(tmax, s.toneHz);
        }
        const double slack = m_fs / r.nfft + 2000;
        double lo = tmax - 1.5 * pick->bw - slack, hi = tmin + 1.5 * pick->bw + slack;
        if (lo > hi)
            lo = hi = 0.5 * (tmin + tmax);   // more than one signal: near the middle
        const int width = int(pick->bw / binHz);
        double power = -1e300, f0 = 0;
        for (int b = std::max(edge + width / 2, binOf(lo)); b <= std::min(kPsdSize - edge - width / 2, binOf(hi)); ++b) {
            const double p = sum[size_t(b + width / 2)] - sum[size_t(b - width / 2)];
            if (p > power) {
                power = p;
                f0 = (b - kPsdSize / 2) * binHz;
            }
        }
        if (power <= -1e300)
            continue;
        LoraDetection d;
        d.bandwidth = pick->bw;
        d.sf = pick->sf;
        d.freqHz = centerHz + f0;
        d.snrDb = power > 0 ? 10 * std::log10(power / (noise * width)) : -30;
        d.ratio = best;
        d.windows = int(seen.size());
        double snapped = 0;
        d.plan = loraPlan(d.freqHz, d.bandwidth, d.sf, &snapped);
        if (!d.plan.isEmpty())
            d.freqHz = snapped;
        found.push_back(d);
    }
    // a signal also shows faintly at the neighbouring rates: keep the sharpest
    std::sort(found.begin(), found.end(), [](const LoraDetection& a, const LoraDetection& b) { return a.ratio > b.ratio; });
    std::vector<LoraDetection> out;
    for (const LoraDetection& d : found) {
        const bool dup = std::any_of(out.begin(), out.end(), [&](const LoraDetection& o) {
            return std::fabs(o.freqHz - d.freqHz) < std::max(o.bandwidth, d.bandwidth) / 2;
        });
        if (!dup)
            out.push_back(d);
    }
    return out;
}

} // namespace sdrint::radio
