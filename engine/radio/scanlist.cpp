// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/scanlist.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <vector>

namespace sdrint::radio {

namespace {
// The part of a channel that is measured, as the receiver's squelch does.
double measuredHalfHz(Mode m) { return halfBandwidthHz(m) * 0.6; }
qint64 key(double hz) { return std::llround(hz); }
} // namespace

// ------------------------------------------------------------ entries

bool ScanEntry::covers(double hz) const { return hz > loHz - 1 && hz < hiHz + 1; }

int ScanEntry::channels() const
{
    return isRange() && stepHz > 0 ? int(std::min(1e9, std::floor((hiHz - loHz) / stepHz + 1e-6))) + 1 : 1;
}

bool ScanEntry::valid() const
{
    return validFrequency(loHz) && validFrequency(hiHz) && hiHz >= loHz && (!isRange() || stepHz >= 1000)
           && channels() <= kMaxScanChannels;
}

QJsonObject ScanEntry::toJson() const
{
    QJsonObject o{{QStringLiteral("lo"), loHz}, {QStringLiteral("mode"), modeName(mode)}, {QStringLiteral("name"), name},
                  {QStringLiteral("on"), on}};
    if (isRange()) {
        o[QStringLiteral("hi")] = hiHz;
        o[QStringLiteral("step")] = stepHz;
    }
    if (heard) {
        o[QStringLiteral("heard")] = heard;
        o[QStringLiteral("lastMs")] = lastMs;
        o[QStringLiteral("lastHz")] = lastHz;
    }
    return o;
}

ScanEntry ScanEntry::fromJson(const QJsonObject& o)
{
    ScanEntry e;
    e.loHz = o.value(QStringLiteral("lo")).toDouble();
    e.hiHz = o.value(QStringLiteral("hi")).toDouble(e.loHz);
    e.stepHz = o.value(QStringLiteral("step")).toDouble();
    e.mode = modeFromName(o.value(QStringLiteral("mode")).toString());
    e.name = o.value(QStringLiteral("name")).toString().left(200);
    e.on = o.value(QStringLiteral("on")).toBool(true);
    e.heard = o.value(QStringLiteral("heard")).toInt();
    e.lastMs = o.value(QStringLiteral("lastMs")).toInteger();
    e.lastHz = o.value(QStringLiteral("lastHz")).toDouble();
    return e;
}

QJsonObject ScanConfig::toJson() const
{
    return {{QStringLiteral("squelchDb"), squelchDb}, {QStringLiteral("resumeSec"), resumeSec}};
}

ScanConfig ScanConfig::fromJson(const QJsonObject& o)
{
    ScanConfig c;
    c.squelchDb = std::clamp(o.value(QStringLiteral("squelchDb")).toDouble(8), 4.0, 40.0);
    c.resumeSec = std::clamp(o.value(QStringLiteral("resumeSec")).toInt(3), 0, 60);
    return c;
}

double defaultScanStep(double hz, Mode m)
{
    if (m == Mode::Wfm)
        return 100000;
    if (hz < 30e6)   // CB
        return 10000;
    if (m == Mode::Am)
        return 25000;
    return hz >= 144e6 && hz < 174e6 ? 5000 : 12500;   // 5 kHz hits the 15, 20 and 25 kHz channels of VHF too
}

bool parseScanRange(const QString& text, double* loHz, double* hiHz)
{
    static const QRegularExpression sep(QStringLiteral("\\s*(?:-|–|—|\\bto\\b)\\s*"), QRegularExpression::CaseInsensitiveOption);
    const QStringList p = text.trimmed().split(sep);
    if (p.size() > 2)
        return false;
    double lo = 0, hi = parseFrequency(p.last());
    // "462550-462725 kHz": the unit stands at the end
    static const QRegularExpression unit(QStringLiteral("[a-z]+\\s*$"), QRegularExpression::CaseInsensitiveOption);
    lo = p.size() == 1 ? hi : parseFrequency(p.first().contains(unit) ? p.first() : p.first() + unit.match(p.last()).captured());
    if (lo <= 0 || hi <= 0)
        return false;
    *loHz = std::min(lo, hi);
    *hiHz = std::max(lo, hi);
    return true;
}

// ------------------------------------------------------------ the known lists (FCC, 47 CFR 95)

QList<ScanEntry> scanPreset(ScanPreset p)
{
    QList<ScanEntry> out;
    auto add = [&](double mhz, const QString& name, Mode m = Mode::Nfm) {
        ScanEntry e;
        e.loHz = e.hiHz = std::round(mhz * 1e6);
        e.mode = m;
        e.name = name;
        out.append(e);
    };
    switch (p) {
    case ScanPreset::Frs:
    case ScanPreset::Gmrs: {   // the same 22 channels; GMRS repeaters send on 15 to 22
        const QString n = p == ScanPreset::Frs ? QStringLiteral("FRS %1") : QStringLiteral("GMRS %1");
        for (int i = 0; i < 7; ++i)
            add(462.5625 + i * 0.025, n.arg(1 + i));
        for (int i = 0; i < 7; ++i)
            add(467.5625 + i * 0.025, n.arg(8 + i));
        for (int i = 0; i < 8; ++i)
            add(462.55 + i * 0.025, n.arg(15 + i));
        break;
    }
    case ScanPreset::GmrsInput:   // what is sent to the repeaters
        for (int i = 0; i < 8; ++i)
            add(467.55 + i * 0.025, QStringLiteral("GMRS %1 input").arg(15 + i));
        break;
    case ScanPreset::Cb: {
        static const int khz[40] = {26965, 26975, 26985, 27005, 27015, 27025, 27035, 27055, 27065, 27075, 27085, 27105, 27115, 27125,
                                    27135, 27155, 27165, 27175, 27185, 27205, 27215, 27225, 27255, 27235, 27245, 27265, 27275, 27285,
                                    27295, 27305, 27315, 27325, 27335, 27345, 27355, 27365, 27375, 27385, 27395, 27405};
        for (int i = 0; i < 40; ++i)
            add(khz[i] / 1000.0, QStringLiteral("CB %1").arg(i + 1), Mode::Am);
        break;
    }
    }
    return out;
}

int addToScanlist(QList<ScanEntry>& list, const QList<ScanEntry>& more)
{
    int added = 0;
    for (const ScanEntry& e : more) {
        auto it = std::find_if(list.begin(), list.end(), [&](const ScanEntry& x) {
            return key(x.loHz) == key(e.loHz) && key(x.hiHz) == key(e.hiHz) && x.mode == e.mode && x.stepHz == e.stepHz;
        });
        if (it == list.end()) {
            list.append(e);
            ++added;
        } else if (!e.name.isEmpty() && !it->name.split(QStringLiteral(" / ")).contains(e.name)) {
            it->name = it->name.isEmpty() ? e.name : it->name + QStringLiteral(" / ") + e.name;
        }
    }
    return added;
}

// ------------------------------------------------------------ scanning

QList<ScanChannel> scanChannels(const QList<ScanEntry>& list, const QSet<qint64>& skip)
{
    QList<ScanChannel> out;
    QSet<qint64> seen = skip;
    for (const bool ranges : {false, true})   // a frequency of its own decides how it is heard, not the range around it
        for (const ScanEntry& e : list) {
            if (!e.on || !e.valid() || e.isRange() != ranges)
                continue;
            for (int i = 0, n = e.channels(); i < n; ++i) {
                const double hz = std::round(e.loHz + i * e.stepHz);
                if (seen.contains(key(hz)))
                    continue;
                seen.insert(key(hz));
                out.append({hz, e.mode});
            }
        }
    std::sort(out.begin(), out.end(), [](const ScanChannel& a, const ScanChannel& b) { return a.freqHz < b.freqHz; });
    return out;
}

QList<ScanStep> planScan(const QList<ScanChannel>& ch)
{
    constexpr double kDc = 1000;   // around the centre there is the dongle's spike
    QList<ScanStep> out;
    std::vector<bool> done(size_t(ch.size()), false);
    for (qsizetype first = 0; first < ch.size(); ++first) {
        if (done[size_t(first)])
            continue;
        // as far up as it goes with the lowest one still in; a little lower if
        // the centre then falls between two channels
        const double top = ch[first].freqHz - measuredHalfHz(ch[first].mode) + kUsableHalfHz - 1000;
        ScanStep best;
        for (int k = 0; k <= 40; ++k) {
            ScanStep s;
            s.centerHz = std::round(top - k * 1250);
            for (qsizetype i = first; i < ch.size() && ch[i].freqHz < s.centerHz + kUsableHalfHz; ++i) {
                const double d = std::fabs(ch[i].freqHz - s.centerHz), h = measuredHalfHz(ch[i].mode);
                if (!done[size_t(i)] && d + h <= kUsableHalfHz && d >= h + kDc)
                    s.channels.append(int(i));
            }
            if (s.channels.size() > best.channels.size())
                best = s;
        }
        for (const int i : std::as_const(best.channels))
            done[size_t(i)] = true;
        out.append(best);
    }
    return out;
}

int busyChannel(const QVector<float>& db, double binHz, double centerHz, const QList<ScanChannel>& channels,
                const QList<int>& which, double squelchDb, QVector<float>* levels)
{
    const int n = int(db.size());
    if (n < 16)
        return -1;
    std::vector<float> sorted(db.begin(), db.end());
    std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.end());
    const double floor = std::pow(10.0, sorted[size_t(n / 2)] / 10.0) + 1e-30;
    auto level = [&](double hz, double half) {   // above the noise; outside the band: nothing
        const long k0 = std::lround((hz - centerHz) / binHz) + n / 2, w = std::max(1L, std::lround(half / binHz));
        if (k0 - w < 0 || k0 + w >= n)
            return -99.0;
        double sum = 0;
        for (long k = k0 - w; k <= k0 + w; ++k)
            sum += std::pow(10.0, db[k] / 10.0);
        return 10 * std::log10(sum / double(2 * w + 1) / floor + 1e-12);
    };
    int best = -1;
    double bestDb = squelchDb;
    for (const int i : which) {
        const ScanChannel& c = channels[i];
        const double half = measuredHalfHz(c.mode), l = level(c.freqHz, half);
        if (levels && i < levels->size())
            (*levels)[i] = float(std::max(l, -20.0));
        if (l < bestDb)
            continue;
        // or is it only the edge of a stronger one beside it?
        const double next = c.mode == Mode::Wfm ? 200000 : c.mode == Mode::Am ? 10000 : 12500;
        if (std::max(level(c.freqHz - next, half), level(c.freqHz + next, half)) > l + 6)
            continue;
        best = i;
        bestDb = l;
    }
    return best;
}

} // namespace sdrint::radio
