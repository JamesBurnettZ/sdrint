// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// VDL Mode 2 on 136.650 - 136.975 MHz: the data link between airliners and
// the ground (ACARS over AVLC). D8PSK at 10,500 symbols a second; a 16-symbol
// training sequence, a scrambled bit stream, a 25-bit header with its own
// FEC, Reed-Solomon (255,249) over the data, HDLC frames with a CRC. Worked
// out from ETSI EN 301 841 / ICAO 9776 as dumpvdl2 (GPL-3.0-or-later)
// implements them.
#pragma once

#include "decode/reed_solomon.h"
#include "dsp/fft.h"
#include "dsp/primitives.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <functional>
#include <optional>
#include <vector>

namespace sdrint::adsb {

inline constexpr double kVdl2SymbolRate = 10500;
inline constexpr int kVdl2Sps = 10;   // the demodulator's samples a symbol
inline constexpr double kVdl2DemodRate = kVdl2SymbolRate * kVdl2Sps;   // 105 kS/s

// An AVLC address: 24 bits, and what it is.
struct Vdl2Address {
    uint32_t addr = 0;
    int type = 0;    // 1 aircraft, 4 ground station (ADM), 5 ground station (DEL), 7 all
    bool status = false;   // destination: the aircraft is on the ground / source: command or response
    bool aircraft() const { return type == 1; }
    bool ground() const { return type == 4 || type == 5; }
};

struct AcarsMessage {
    char mode = 0;
    QString registration, label, flight, msgNo, text;
    char blockId = 0;
    bool downlink = false;   // sent by the aircraft
};

struct Vdl2Frame {
    Vdl2Address src, dst;
    uint8_t control = 0;
    QByteArray info;
    std::optional<AcarsMessage> acars;
    QString kind() const;   // "ACARS", "I-frame", "S-frame" or "U-frame"
};

// One AVLC frame (without the flags and with its CRC) as received.
std::optional<Vdl2Frame> parseVdl2Frame(const QByteArray& frame);
// The ACARS message of an AVLC frame's information field (after FF FF 01).
std::optional<AcarsMessage> parseVdl2Acars(const QByteArray& info);

// One channel: finds and decodes the bursts in samples at kVdl2DemodRate.
class Vdl2Demod {
public:
    using Frame = std::function<void(const Vdl2Frame&)>;
    Vdl2Demod();
    void reset();
    void setCallback(Frame f) { m_frame = std::move(f); }
    void process(const dsp::cf* x, size_t n);
    quint64 bursts() const { return m_bursts; }
    quint64 badCrc() const { return m_badCrc; }

private:
    double syncError(size_t at, double* freq) const;
    bool quickReject(size_t at) const;
    bool decodeBurst(size_t at, double freq, size_t* used);
    std::vector<uint8_t> bitsFrom(size_t at, double freq, int symbols) const;

    std::vector<dsp::cf> m_buf;
    std::vector<float> m_ph;   // the phase of each sample
    size_t m_scan = 0;
    decode::ReedSolomon m_rs;
    Frame m_frame;
    quint64 m_bursts = 0, m_badCrc = 0;
};

// For the tests: the symbols (their absolute phases, in units of pi/4) of a
// burst carrying these AVLC frames (without their CRCs, which it adds).
std::vector<int> vdl2TestSymbols(const QList<QByteArray>& frames);
QByteArray vdl2TestAddress(uint32_t addr, int type, bool status, bool last);
QByteArray vdl2TestAcars(const QString& reg, const QString& label, char blockId, const QString& msgNo,
                         const QString& flight, const QString& text);

} // namespace sdrint::adsb
