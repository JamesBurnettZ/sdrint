// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The scanlist: frequencies and ranges the user wants to listen in on. A scan
// goes over them again and again and stops where somebody talks. This is what
// it needs to know without a dongle: the channels, how to get over them in few
// steps, which of them are busy, and the well-known lists.
#pragma once

#include "radio/plan.h"

#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QVector>

namespace sdrint::radio {

constexpr int kMaxScanChannels = 20000;

struct ScanEntry {
    double loHz = 0, hiHz = 0;   // the same: one frequency
    double stepHz = 0;           // between the channels of a range
    Mode mode = Mode::Nfm;
    QString name;
    bool on = true;
    qint64 lastMs = 0;           // last heard, ...
    double lastHz = 0;           // ... and where in the range
    int heard = 0;               // times a scan stopped here

    bool isRange() const { return hiHz > loHz; }
    bool covers(double hz) const;
    int channels() const;
    bool valid() const;
    QJsonObject toJson() const;
    static ScanEntry fromJson(const QJsonObject& o);
};

struct ScanConfig {
    double squelchDb = 8;    // stops at what is this far above the noise
    int resumeSec = 3;       // goes on when it was quiet this long
    QJsonObject toJson() const;
    static ScanConfig fromJson(const QJsonObject& o);
};

struct ScanChannel {
    double freqHz = 0;
    Mode mode = Mode::Nfm;
};

struct ScanStep {
    double centerHz = 0;
    QList<int> channels;   // indices
};

enum class ScanPreset { Frs, Gmrs, GmrsInput, Cb };

QList<ScanEntry> scanPreset(ScanPreset p);
double defaultScanStep(double hz, Mode m);   // the usual channel spacing there
// "462.5625", "462.55-462.725", "462.55 to 462.725 MHz"; false: neither
bool parseScanRange(const QString& text, double* loHz, double* hiHz);
// Adds what is not on the list; a channel that is there under another name gets both.
int addToScanlist(QList<ScanEntry>& list, const QList<ScanEntry>& more);

// Every channel of what is ticked, once, lowest first.
QList<ScanChannel> scanChannels(const QList<ScanEntry>& list, const QSet<qint64>& skip = {});
QList<ScanStep> planScan(const QList<ScanChannel>& channels);
// The busiest channel of a step (index into channels), or -1. db: the power per
// bin around centerHz, lowest frequency first. levels (if given, as long as
// channels): each channel of the step gets its level above the noise, in dB.
int busyChannel(const QVector<float>& db, double binHz, double centerHz, const QList<ScanChannel>& channels,
                const QList<int>& which, double squelchDb, QVector<float>* levels = nullptr);

} // namespace sdrint::radio
