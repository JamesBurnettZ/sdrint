// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// UAT, the Universal Access Transceiver on 978 MHz (US, below 18,000 ft):
// aircraft send their own position (ADS-B), the ground stations send traffic
// (TIS-B, ADS-R) and weather and flight information (FIS-B). 1.041667 Mbit/s
// CPFSK; frames have a 36-bit sync and Reed-Solomon parity. Worked out from
// RTCA DO-282 as dump978 (GPL-2.0-or-later) implements it.
#pragma once

#include "adsb/aircraft_tracker.h"
#include "decode/reed_solomon.h"
#include "dsp/fft.h"

#include <QByteArray>
#include <functional>
#include <optional>
#include <vector>

namespace sdrint::adsb {

inline constexpr double kUatRate = 2083334;   // two samples a bit
inline constexpr int kUatShortBits = 240, kUatLongBits = 384, kUatUplinkBits = 4416;

// One decoded downlink (aircraft or TIS-B / ADS-R) frame.
struct UatReport {
    int payloadType = 0;
    int addressQualifier = 0;   // 0 ADS-B, 1 national, 2 TIS-B, 3 TIS-B other, 4 vehicle, 5 beacon, 6 ADS-R
    DirectReport report;
    bool onGround = false;
    std::optional<int> emergency;
};
// The frame (18 or 34 bytes, after error correction) as a report.
std::optional<UatReport> parseUatDownlink(const uint8_t* frame, int length);

// A ground station's uplink (432 bytes after error correction).
struct UatUplink {
    std::optional<double> lat, lon;   // of the ground station
    int infoFrames = 0;
    QList<int> infoTypes;
};
UatUplink parseUatUplink(const uint8_t* data);

// Finds and corrects the frames in the stream of phase steps.
class UatDemod {
public:
    using Downlink = std::function<void(const UatReport&, int corrected)>;
    using Uplink = std::function<void(const UatUplink&, int corrected)>;
    UatDemod();
    void reset();
    void setCallbacks(Downlink d, Uplink u)
    {
        m_downlink = std::move(d);
        m_uplink = std::move(u);
    }
    // Complex samples at kUatRate, centred on 978 MHz.
    void process(const dsp::cf* x, size_t n);
    quint64 badFrames() const { return m_bad; }

private:
    bool tryDownlink(size_t at, float centre);
    bool tryUplink(size_t at, float centre);
    void bitsAt(size_t at, int bits, float centre, uint8_t* out) const;

    std::vector<float> m_phi;   // phase step per sample
    dsp::cf m_last{1, 0};
    size_t m_scan = 0;
    uint64_t m_reg[2] = {0, 0};
    decode::ReedSolomon m_short, m_long, m_up;
    Downlink m_downlink;
    Uplink m_uplink;
    quint64 m_bad = 0;
};

// For the tests: a whole frame as it is sent (sync, data and parity bits).
std::vector<uint8_t> uatTestDownlinkBits(const QByteArray& payload);   // 18 or 34 bytes
std::vector<uint8_t> uatTestUplinkBits(const QByteArray& data);        // 432 bytes
// payload of a long ADS-B frame (type 1) with position, altitude, velocity and call sign
QByteArray uatTestLongFrame(uint32_t address, double lat, double lon, int altitudeFt, double nsKt, double ewKt,
                            const QString& callsign, int emitter);

} // namespace sdrint::adsb
