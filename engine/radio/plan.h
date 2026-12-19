// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Groups channels into batches that one tuning of the dongle covers, so the
// channels of a batch are watched at the same time and a scan only hops
// between batches. Each batch's centre keeps every channel clear of the
// dongle's DC spike in the middle of the band.
#pragma once

#include <QList>
#include <QString>

namespace sdrint::radio {

constexpr double kSampleRate = 2048000;   // channel rates divide it: 32 kHz (NBFM), 256 kHz (WFM)
constexpr double kUsableHalfHz = 800000;  // the dongle's filter rolls off beyond this
constexpr double kDcGuardHz = 12000;      // keep channels this far from the centre

constexpr double kMinFreqHz = 24e6;       // R820T range
constexpr double kMaxFreqHz = 1766e6;

enum class Mode { Nfm, Wfm, Am };
double halfBandwidthHz(Mode m);   // of a channel's filter
QString modeName(Mode m);         // "nfm", "wfm", "am"
QString modeLabel(Mode m);        // "NBFM", "WFM", "AM"
Mode modeFromName(const QString& s);
Mode guessMode(double hz);        // what is usual on a frequency
bool validFrequency(double hz);
double parseFrequency(const QString& text);   // "460.45", "460.45 MHz", "460450 kHz" -> Hz; 0: not a valid frequency

struct PlanChannel {
    double freqHz = 0;
    double halfBwHz = 0;
};

struct Batch {
    double centerHz = 0;
    QList<int> channels;   // indices into the planned list
};

// channels need not be sorted; every channel ends up in exactly one batch.
QList<Batch> planBatches(const QList<PlanChannel>& channels, double usableHalfHz = kUsableHalfHz,
                         double dcGuardHz = kDcGuardHz);

} // namespace sdrint::radio
