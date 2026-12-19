// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/classifier.h"

#include "dsp/fft.h"

#include <algorithm>
#include <cmath>

namespace sdrint::radio {

namespace {
constexpr double kRate = decode::TapBlock::kNarrowRate;
}

void Classifier::reset()
{
    *this = Classifier();
}

void Classifier::feed(const decode::TapBlock& b, int baud)
{
    if (b.wfm) {
        m_result = {QStringLiteral("WFM"), false, 0};
        return;
    }
    if (!b.open) {
        m_x.clear();   // only unbroken stretches of signal are looked at
        return;
    }
    if (m_skip > 0) {
        m_skip -= qint64(b.narrow.size());
        return;
    }
    m_x.insert(m_x.end(), b.narrow.begin(), b.narrow.end());
    if (m_x.size() >= size_t(kRate / 2)) {
        judge(baud);
        m_x.clear();
        // once it is clear what it is, a look now and then is enough
        if (m_votes[0] + m_votes[1] + m_votes[2] + m_votes[3] >= 6)
            m_skip = qint64(kRate * 4);
    }
}

void Classifier::judge(int baud)
{
    const size_t n = m_x.size();
    std::vector<dsp::cf> y(n);
    dsp::FirDecimator lp;
    lp.configure(dsp::designLowpass(65, 6500, kRate), 1);
    lp.process(m_x.data(), n, y.data());

    double ms = 0, mean = 0;
    for (size_t i = 100; i < n; ++i) {
        const double a = std::abs(y[i]);
        mean += a;
        ms += a * a;
    }
    const double cnt = double(n - 100);
    mean /= cnt;
    ms /= cnt;
    const double cv = std::sqrt(std::max(0.0, ms - mean * mean)) / (mean + 1e-12);

    dsp::FmDiscriminator disc;
    disc.configure(kRate, 1.0);   // Hz
    std::vector<float> f(n);
    disc.process(y.data(), n, f.data());
    double fm = 0, fs = 0;
    for (size_t i = 100; i < n; ++i)
        fm += f[i];
    fm /= cnt;
    for (size_t i = 100; i < n; ++i)
        fs += (f[i] - fm) * (f[i] - fm);
    fs = std::sqrt(fs / cnt);   // rms deviation

    // how much of the power is in one spectral line
    constexpr int kN = 8192;
    double line = 0, total = 1e-30;
    if (n >= size_t(kN) + 200) {
        dsp::Fft fft(kN);
        const std::vector<float> w = dsp::hannWindow(kN);
        std::vector<dsp::cf> s(kN);
        for (int i = 0; i < kN; ++i)
            s[size_t(i)] = y[size_t(i) + 200] * w[size_t(i)];
        fft.forward(s.data());
        std::vector<double> p(kN);
        for (int i = 0; i < kN; ++i)
            total += p[size_t(i)] = std::norm(s[size_t(i)]);
        const int top = int(std::max_element(p.begin(), p.end()) - p.begin());
        for (int k = -2; k <= 2; ++k)
            line += p[size_t((top + k + kN) % kN)];
    }
    const double share = line / total;

    if (baud) {
        ++m_votes[3];
        m_baud = baud;
    } else if (share > 0.8 && fs < 400 && cv < 0.25) {
        ++m_votes[0];
    } else if (share > 0.25 && cv > 0.18) {
        ++m_votes[1];
    } else if (cv < 0.38) {
        ++m_votes[2];
    } else {
        return;   // mostly noise (whose envelope varies by 0.52): too weak to tell
    }
    const int best = int(std::max_element(m_votes, m_votes + 4) - m_votes);
    // a pause in speech looks like a carrier, speech never looks like a symbol clock twice
    if (m_votes[3] >= 2 || best == 3)
        m_result = {QStringLiteral("FSK %1 Bd").arg(m_baud), true, m_baud};
    else if (m_votes[1] > m_votes[2])
        m_result = {QStringLiteral("AM"), false, 0};
    else if (m_votes[2] > 0)
        m_result = {QStringLiteral("FM"), false, 0};
    else
        m_result = {QStringLiteral("Carrier"), false, 0};
}

std::vector<Peak> findPeaks(const float* db, int n, double firstHz, double binHz, double thresholdDb)
{
    std::vector<Peak> out;
    if (n < 64)
        return out;
    // the noise: the median of 100 kHz around each place (it is not flat across
    // the dongle's band), but never above the lower part of the whole
    const int block = std::max(16, int(100000 / binHz));
    std::vector<float> tmp(db, db + n), noise(size_t(n), 0.f);
    std::nth_element(tmp.begin(), tmp.begin() + n / 2, tmp.end());
    const float overall = tmp[size_t(n / 2)];
    for (int b = 0; b < n; b += block) {
        const int lo = std::max(0, b - block), hi = std::min(n, b + 2 * block);
        tmp.assign(db + lo, db + hi);
        std::nth_element(tmp.begin(), tmp.begin() + long(tmp.size() * 2 / 5), tmp.end());
        const float m = std::min(tmp[tmp.size() * 2 / 5], overall + 3.f);
        std::fill(noise.begin() + b, noise.begin() + std::min(n, b + block), m);
    }
    // light smoothing: 3 bins of power
    std::vector<float> s(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        float p = 0;
        int c = 0;
        for (int k = std::max(0, i - 1); k <= std::min(n - 1, i + 1); ++k, ++c)
            p += std::pow(10.f, db[k] / 10);
        s[size_t(i)] = 10 * std::log10(p / float(c)) - noise[size_t(i)];
    }
    const int gap = int(4000 / binHz);   // a dip this narrow does not end a signal
    int i = 0;
    while (i < n) {
        if (s[size_t(i)] < thresholdDb) {
            ++i;
            continue;
        }
        int lo = i, hi = i, quiet = 0;
        for (int k = i; k < n && quiet <= gap; ++k) {
            if (s[size_t(k)] >= thresholdDb)
                hi = k, quiet = 0;
            else
                ++quiet;
        }
        i = hi + gap + 1;
        // the sides of a strong signal are not part of its width
        const float top = *std::max_element(s.begin() + lo, s.begin() + hi + 1);
        const float cut = std::max(float(thresholdDb), top - 23);
        while (lo < hi && s[size_t(lo)] < cut)
            ++lo;
        while (hi > lo && s[size_t(hi)] < cut)
            --hi;
        double sum = 0, at = 0;
        for (int k = lo; k <= hi; ++k) {
            const double p = std::pow(10.0, s[size_t(k)] / 10) - 1;
            sum += p;
            at += p * k;
        }
        Peak p;
        // the middle of a wide flat signal, the centre of mass of a narrow one
        const double mid = (hi - lo) * binHz > 60000 ? (lo + hi) / 2.0 : at / sum;
        p.freqHz = firstHz + mid * binHz;
        p.widthHz = (hi - lo + 1) * binHz;
        p.snrDb = top;
        out.push_back(p);
    }
    std::sort(out.begin(), out.end(), [](const Peak& a, const Peak& b) { return a.snrDb > b.snrDb; });
    return out;
}

bool isDongleSpur(double hz, double widthHz)
{
    constexpr double kClock = 28.8e6;
    return widthHz < 4500 && std::fabs(hz - std::round(hz / kClock) * kClock) < 5000;
}

double snapFrequency(double hz, double widthHz)
{
    if (hz > 87.4e6 && hz < 108.1e6 && widthHz > 30000)
        return std::round((hz - 100e3) / 200e3) * 200e3 + 100e3;
    auto raster = [hz](double step) { return std::round(hz / step) * step; };
    if (hz > 400e6) {   // UHF and above: 12.5 kHz channels, with 6.25 kHz ones in between
        const double c = raster(12500);
        return std::fabs(c - hz) <= 3000 ? c : raster(6250);
    }
    if (hz >= 118e6 && hz < 137e6)   // airband (8.33 kHz channels are not used everywhere)
        return raster(5000);
    return raster(2500);   // VHF: 15, 12.5, 7.5 and 5 kHz channels side by side
}

} // namespace sdrint::radio
