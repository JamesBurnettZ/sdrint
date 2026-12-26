// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The hit list: every signal a sweep found or the user typed in, with what is
// known about it. Kept in hits.json.
#pragma once

#include "radio/classifier.h"
#include "radio/plan.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <optional>

namespace sdrint::radio {

struct Hit {
    enum Confidence { None, Likely, Confirmed };

    quint64 id = 0;
    QString service;         // "aprs", "adsb", "mesh", "meshcore": a receiver of its own; else empty
    double freqHz = 0;
    double measuredHz = 0;   // by the sweeps, averaged; freqHz is the channel nearest to it
    double widthHz = 0;
    Mode mode = Mode::Nfm;
    QString modulation;      // "FM", "FSK 4800 Bd", ...
    QString protocol;        // "P25 Phase 1", "Analog voice", ...
    Confidence confidence = None;
    double snrDb = 0;        // latest
    double peakDb = 0;
    qint64 firstMs = 0, lastMs = 0;
    int seen = 0;            // sweeps that found it
    int looks = 0;           // sweeps that looked there since it was first found
    int tries = 0;           // times it was listened to without learning what it is
    qint64 lastTryMs = 0;
    bool isNew = true;       // since "Mark all as known"
    bool ignored = false;
    bool manual = false;     // typed in by the user
    QString note;
    decode::ChannelUse channel = decode::ChannelUse::Unknown;   // as decoded
    bool channelChecked = false;   // it was listened to long enough to tell
    bool markedControl = false;    // by the user: a net control station, say

    bool control() const { return markedControl || channel == decode::ChannelUse::Control; }
    // nothing more to find out by listening to it
    bool settled() const
    {
        return confidence == Confirmed && (channelChecked || channel != decode::ChannelUse::Unknown || !decode::isTrunkable(protocol));
    }
    // The Sweep tab's list: only what sweeps found and verified. (Frequencies
    // tuned on the Tuner or a tab are known here too, to learn what they are,
    // but not listed.)
    bool listed() const { return service.isEmpty() && seen > 0 && confidence == Confirmed; }
    int activePercent() const { return looks > 0 ? int(100.0 * seen / looks + 0.5) : 0; }
    QString widthClass() const;   // "Narrow", "Wide", ...
    QJsonObject toJson() const;
    static Hit fromJson(const QJsonObject& o);
};

class HitList : public QObject {
    Q_OBJECT
public:
    explicit HitList(QObject* parent = nullptr);
    void load(const QString& path);
    void save();

    const QList<Hit>& hits() const { return m_hits; }
    const Hit* find(quint64 id) const;
    const Hit* at(double hz, double toleranceHz = 5000) const;
    const Hit* service(const QString& source) const;

    quint64 add(double hz, Mode mode, bool manual);   // or the one that is there already
    // A sweep looked at lo..hi and found these. Returns the ids seen.
    QList<quint64> swept(double loHz, double hiHz, const std::vector<Peak>& peaks);
    void identified(quint64 id, const QString& modulation, const QString& protocol, Hit::Confidence c);
    // where it is exactly, and how wide (a LoRa channel found): unless typed in or being listened to
    void place(quint64 id, double hz, double widthHz);
    void tried(quint64 id);
    void hold(quint64 id, bool on);   // being listened to: sweeps do not correct its frequency
    void setServiceFrequency(const QString& source, double hz);
    void setIgnored(quint64 id, bool on);
    void setNote(quint64 id, const QString& note);
    void setMode(quint64 id, Mode m);
    void setChannel(quint64 id, decode::ChannelUse use, bool checked);
    void markControl(quint64 id, bool on);
    void remove(quint64 id);
    void clearFound();          // everything but the receivers and what is ignored
    void clearIgnored();        // what is ignored (learned as noise)
    void markAllKnown();
    void ignoreAllFound();      // "learn my noise"

signals:
    void changed();             // at most a few times a second

private:
    Hit* get(quint64 id);
    void touch();
    QList<Hit> m_hits;
    QSet<quint64> m_held;
    quint64 m_next = 1;
    QString m_path;
    QTimer m_notify, m_save;
};

} // namespace sdrint::radio
