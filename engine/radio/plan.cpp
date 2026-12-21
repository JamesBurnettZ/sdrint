// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/plan.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <vector>

namespace sdrint::radio {

double halfBandwidthHz(Mode m)
{
    return m == Mode::Wfm ? 100000 : m == Mode::Am ? 5000 : 8000;
}

QString modeName(Mode m)
{
    return m == Mode::Wfm ? QStringLiteral("wfm") : m == Mode::Am ? QStringLiteral("am") : QStringLiteral("nfm");
}

QString modeLabel(Mode m)
{
    return m == Mode::Wfm ? QStringLiteral("WFM") : m == Mode::Am ? QStringLiteral("AM") : QStringLiteral("NBFM");
}

Mode modeFromName(const QString& s)
{
    return s == QLatin1String("wfm") ? Mode::Wfm : s == QLatin1String("am") ? Mode::Am : Mode::Nfm;
}

Mode guessMode(double hz)
{
    if (hz >= 87.5e6 && hz <= 108e6)
        return Mode::Wfm;
    if ((hz >= 108e6 && hz < 137e6) || (hz >= 225e6 && hz < 400e6))   // airband, military airband
        return Mode::Am;
    if (hz >= 26.96e6 && hz <= 27.41e6)   // CB
        return Mode::Am;
    return Mode::Nfm;
}

bool validFrequency(double hz)
{
    return std::isfinite(hz) && hz >= kMinFreqHz && hz <= kMaxFreqHz;
}

double parseFrequency(const QString& text)
{
    QString t = text.trimmed().toLower().remove(QLatin1Char(' '));
    double scale = 1e6;
    if (t.endsWith(QLatin1String("ghz"))) { scale = 1e9; t.chop(3); }
    else if (t.endsWith(QLatin1String("mhz"))) { t.chop(3); }
    else if (t.endsWith(QLatin1String("khz"))) { scale = 1e3; t.chop(3); }
    else if (t.endsWith(QLatin1String("hz"))) { scale = 1; t.chop(2); }
    t.replace(QLatin1Char(','), QLatin1Char('.'));
    bool ok = false;
    const double v = t.toDouble(&ok);
    if (!ok)
        return 0;
    const double hz = std::round(v * scale);
    return validFrequency(hz) ? hz : 0;
}

namespace {

// A centre for channels [i, j] (sorted) that keeps all of them inside the
// usable band and away from DC, as close to their middle as possible.
std::optional<double> findCenter(const QList<PlanChannel>& ch, const std::vector<int>& order, int i, int j,
                                 double usable, double guard)
{
    double lo = -1e18, hi = 1e18;   // allowed range of the centre
    for (int k = i; k <= j; ++k) {
        const PlanChannel& c = ch[order[size_t(k)]];
        lo = std::max(lo, c.freqHz + c.halfBwHz - usable);
        hi = std::min(hi, c.freqHz - c.halfBwHz + usable);
    }
    if (lo > hi)
        return std::nullopt;
    auto clearOfDc = [&](double center) {
        for (int k = i; k <= j; ++k) {
            const PlanChannel& c = ch[order[size_t(k)]];
            if (std::fabs(c.freqHz - center) < c.halfBwHz + guard)
                return false;
        }
        return true;
    };
    // candidates: the middle, the range ends, and the gaps beside each channel
    const double mid = (ch[order[size_t(i)]].freqHz + ch[order[size_t(j)]].freqHz) / 2;
    std::vector<double> cand{mid, lo, hi};
    for (int k = i; k <= j; ++k) {
        const PlanChannel& c = ch[order[size_t(k)]];
        cand.push_back(c.freqHz - c.halfBwHz - guard - 1);
        cand.push_back(c.freqHz + c.halfBwHz + guard + 1);
        if (k < j)
            cand.push_back((c.freqHz + ch[order[size_t(k + 1)]].freqHz) / 2);
    }
    std::optional<double> best;
    for (double c : cand) {
        c = std::round(std::clamp(c, lo, hi));
        if (c < lo || c > hi || !clearOfDc(c))
            continue;
        if (!best || std::fabs(c - mid) < std::fabs(*best - mid))
            best = c;
    }
    return best;
}

} // namespace

QList<Batch> planBatches(const QList<PlanChannel>& channels, double usableHalfHz, double dcGuardHz)
{
    QList<Batch> out;
    std::vector<int> order(size_t(channels.size()));
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return channels[a].freqHz < channels[b].freqHz; });
    const int n = int(order.size());
    std::vector<bool> done(size_t(n), false);
    auto fits = [&](int k, double c) {
        const PlanChannel& ch = channels[order[size_t(k)]];
        const double d = std::fabs(ch.freqHz - c);
        return d + ch.halfBwHz <= usableHalfHz && d >= ch.halfBwHz + dcGuardHz;
    };
    int i = 0;
    while (true) {
        while (i < n && done[size_t(i)])
            ++i;
        if (i >= n)
            break;
        const PlanChannel& first = channels[order[size_t(i)]];
        // Candidate centres: a gap-free run around its middle (best for small
        // clusters), and the band stretched as far up as it goes from the
        // lowest channel, leaving the few channels in the DC hole for a later
        // batch (best for dense ranges).
        std::vector<double> cand{std::round(first.freqHz - first.halfBwHz + usableHalfHz)};
        int j = i;
        while (j + 1 < n) {
            const PlanChannel& b = channels[order[size_t(j + 1)]];
            if ((b.freqHz + b.halfBwHz) - (first.freqHz - first.halfBwHz) > 2 * usableHalfHz - dcGuardHz)
                break;
            ++j;
        }
        for (; j >= i; --j) {
            if (auto c = findCenter(channels, order, i, j, usableHalfHz, dcGuardHz)) {
                cand.push_back(*c);
                break;
            }
        }
        double bestC = 0;
        int bestCount = -1;
        for (double c : cand) {
            if (!fits(i, c))
                continue;
            int count = 0;
            for (int k = i; k < n && channels[order[size_t(k)]].freqHz <= c + usableHalfHz; ++k)
                if (!done[size_t(k)] && fits(k, c))
                    ++count;
            if (count > bestCount) {   // the gap-free centre comes last and wins ties
                bestCount = count;
                bestC = c;
            } else if (count == bestCount) {
                bestC = c;
            }
        }
        Batch b;
        if (bestCount < 0) {   // cannot happen for a channel narrower than the band; be safe
            b.centerHz = first.freqHz - first.halfBwHz - dcGuardHz - 1;
            b.channels.append(order[size_t(i)]);
            done[size_t(i)] = true;
        } else {
            b.centerHz = bestC;
            for (int k = i; k < n && channels[order[size_t(k)]].freqHz <= bestC + usableHalfHz; ++k) {
                if (!done[size_t(k)] && fits(k, bestC)) {
                    b.channels.append(order[size_t(k)]);
                    done[size_t(k)] = true;
                }
            }
        }
        out.append(b);
    }
    return out;
}

} // namespace sdrint::radio
