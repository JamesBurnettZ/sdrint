// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/collector.h"

namespace sdrint {

CollectorStats Collector::stats() const
{
    CollectorStats s;
    s.framesDetected = m_detected.load();
    s.badCrc = m_badCrc.load();
    s.validPackets = m_valid.load();
    s.levelDbfs = m_level.load();
    s.lastEventMs = m_lastEvent.load();
    s.sampleRate = m_rate.load();
    return s;
}

void Collector::publishRow(dsp::SpectrumRow&& row)
{
    if (dsp::SpectrumBus* b = m_bus.data())
        b->offer(std::move(row));
}

void Collector::noteEvent(const Event& e)
{
    m_lastEvent.store(e.tsMs);
    emit eventDecoded(e);
}

} // namespace sdrint
