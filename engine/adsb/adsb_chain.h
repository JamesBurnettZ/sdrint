// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// ADS-B receive chain: u8 IQ @ 2 MS/s centred on 1090 MHz
//   -> magnitude (lookup table) -> Mode S preamble detection
//   -> pulse-position bit slicing -> CRC-24 / ICAO filter / DF17 bit fix
//   -> message decoding -> aircraft tracking -> events.
#pragma once

#include "adsb/aircraft_tracker.h"
#include "adsb/modes.h"
#include "core/event.h"
#include "dsp/spectrum_tap.h"

#include <functional>
#include <vector>

namespace sdrint::adsb {

struct AdsbChainConfig {
    double sampleRate = 2000000;
    double centerHz = 1090e6;
    bool bitFix = true;
};

struct AdsbChainStats {
    quint64 preambles = 0;       // candidate frames that passed the preamble checks
    quint64 badCrc = 0;
    quint64 validFrames = 0;     // valid Mode S messages
    quint64 corrected = 0;
    quint64 samplesIn = 0;
    int aircraft = 0;
};

class AdsbChain {
public:
    using EventCallback = std::function<void(const Event&)>;
    using MessageCallback = std::function<void(const Message&)>;

    explicit AdsbChain(const AdsbChainConfig& cfg = {});
    void configure(const AdsbChainConfig& cfg);
    void setEventCallback(EventCallback cb) { m_eventCb = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { m_msgCb = std::move(cb); }
    void setHome(std::optional<double> lat, std::optional<double> lon) { m_tracker.setHome(lat, lon); }
    // Wall-clock time of the first sample; event times advance with the sample clock.
    // Time of the next sample (ms since the epoch). The sample counter keeps
    // running across restarts, so the clock is anchored at the current count.
    void setStartTime(qint64 ms)
    {
        m_startMs = ms;
        m_startSamples = m_samplesIn;
    }

    void processU8(const uint8_t* iq, size_t bytes);

    dsp::SpectrumTap& spectrumTap() { return m_tap; }
    AircraftTracker& tracker() { return m_tracker; }
    Decoder& decoder() { return m_decoder; }
    AdsbChainStats stats() const;
    double takeSignalLevelDbfs();
    qint64 nowMs() const;

private:
    void demodulate(int count);

    AdsbChainConfig m_cfg;
    std::vector<uint16_t> m_magLut;   // indexed by I | Q << 8
    std::vector<float> m_powLut;
    std::vector<uint16_t> m_mag;      // overlap + current block
    int m_overlap = 0;
    Decoder m_decoder;
    AircraftTracker m_tracker;
    dsp::SpectrumTap m_tap;
    quint64 m_preambles = 0;
    quint64 m_samplesIn = 0;
    qint64 m_startMs = 0;
    quint64 m_startSamples = 0;   // m_samplesIn at m_startMs
    qint64 m_lastExpireMs = 0;
    double m_powerAcc = 0;
    quint64 m_powerCount = 0;
    EventCallback m_eventCb;
    MessageCallback m_msgCb;
};

} // namespace sdrint::adsb
