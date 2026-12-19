// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// P25 trunking: which conversation is on which frequency. Reads the lines
// dsd-fme logs for a control channel (and for the updates sent on voice
// channels). A channel number means nothing without the site's "identifier
// updates", which give the base frequency, the spacing, and whether the
// channel is FDMA (Phase 1, one call) or TDMA (Phase 2, calls in time slots).
// They are kept for each control channel: dsd-fme's own table still holds the
// previous system's after a retune.
#pragma once

#include <QHash>
#include <QMetaType>
#include <QList>
#include <QString>

namespace sdrint::decode {

struct P25Grant {
    qint64 freqHz = 0;        // of the voice channel
    int slot = 0;             // TDMA: 1 or 2 (up to 4); FDMA: 0
    quint32 target = 0;       // talkgroup, or radio if unit is set
    quint32 source = 0;       // the radio that talks; 0: not said
    bool unit = false;        // a call to one radio
    bool encrypted = false, emergency = false;

    bool sameCall(const P25Grant& o) const { return freqHz == o.freqHz && slot == o.slot && target == o.target && unit == o.unit; }
    void merge(const P25Grant& o);   // updates say less than the grant did
    QString text() const;
};

class P25Trunk {
public:
    void tune(double hz);                     // the frequency the next lines come from
    QList<P25Grant> line(const QString& line);
    // What Phase 2 voice is scrambled with: the system's public identity (WACN,
    // system ID and NAC), in dsd-fme's form. Empty: not known yet.
    QString system() const;
    void setSystem(const QString& s) { m_lastSystem = s; }

private:
    struct Channels {
        qint64 base = 0, spacing = 0;
        int perCarrier = 1;
    };
    struct Site {
        Channels ids[16];
        QString system;
    };
    Site& site() { return m_sites[m_site]; }
    bool locate(int channel, P25Grant& g) const;

    QHash<qint64, Site> m_sites;      // by control channel
    QHash<qint64, qint64> m_voice;    // voice channel -> its control channel
    qint64 m_site = 0;
    QString m_lastSystem;
    int m_id = -1, m_idSlots = 1;     // an identifier update takes two lines
};

} // namespace sdrint::decode

Q_DECLARE_METATYPE(sdrint::decode::P25Grant)
