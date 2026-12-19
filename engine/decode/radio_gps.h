// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Positions that digital radios send (DMR location reports and the like),
// picked out of dsd-fme's log.
#pragma once

#include "core/event.h"

#include <QHash>

namespace sdrint::decode {

class RadioGps {
public:
    // One line of the log. `from` is the radio heard last, for formats that do
    // not name the sender. Returns a report once its last line has passed.
    std::optional<Event> line(const QString& text, const QString& protocol, const QString& from, qint64 nowMs);
    std::optional<Event> flush(qint64 nowMs);   // no more lines for now
    bool pending() const { return m_cur.has_value(); }
    void reset();                               // another frequency; where the radios were is kept

private:
    struct Fix { double lat, lon; qint64 ms; };
    bool believable(const Event& e);
    QString m_src;
    qint64 m_fixTime = 0;
    std::optional<Event> m_cur;
    QHash<QString, Fix> m_good, m_doubt;
};

} // namespace sdrint::decode
