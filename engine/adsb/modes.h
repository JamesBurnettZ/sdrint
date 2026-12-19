// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Mode S / ADS-B (1090 MHz Extended Squitter) message validation and decoding.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <cstdint>
#include <optional>

namespace sdrint::adsb {

constexpr int kLongBits = 112;
constexpr int kShortBits = 56;

// CRC-24 with the Mode S generator polynomial 0x1FFF409, over whole bytes.
uint32_t crc24(const uint8_t* data, int nbytes);
// Remainder of the data bits XOR the 24-bit parity field (0 for a valid DF17).
uint32_t syndrome(const uint8_t* msg, int bits);
// Frame length in bits for a downlink format.
int frameBits(int df);
// Tries to fix one flipped bit in a 112-bit message. Returns the corrected
// bit index (0-based) or -1.
int fixSingleBit(uint8_t* msg, uint32_t syn);

// Reads bits [first, last] (1-based, inclusive, as in the ICAO documents).
uint32_t bits(const uint8_t* msg, int first, int last);

// Short-lived list of ICAO addresses seen in CRC-validated DF11/17/18 frames.
// Address/parity frames (DF0/4/5/16/20/21) and DF11 with a non-zero
// interrogator code are accepted only for addresses on this list.
class IcaoFilter {
public:
    explicit IcaoFilter(qint64 ttlMs = 60000) : m_ttl(ttlMs) {}
    void add(uint32_t icao, qint64 nowMs) { m_seen.insert(icao, nowMs); }
    bool contains(uint32_t icao, qint64 nowMs) const;
    void expire(qint64 nowMs);
    int size() const { return int(m_seen.size()); }
    void clear() { m_seen.clear(); }

private:
    qint64 m_ttl;
    QHash<uint32_t, qint64> m_seen;
};

struct CprFrame {
    bool odd = false;
    uint32_t lat = 0;   // 17 bits
    uint32_t lon = 0;   // 17 bits
};

struct Message {
    int df = -1;
    int bits = 0;
    uint8_t raw[14] = {};
    uint32_t icao = 0;
    int correctedBit = -1;   // bit index fixed by single-bit correction

    int typeCode = -1;       // ME type code for DF17/18
    QString callsign;
    QString category;        // emitter category ("A7" = rotorcraft), from type codes 1-4
    std::optional<int> altitudeFt;
    bool gnssAltitude = false;
    std::optional<CprFrame> cpr;
    std::optional<double> groundSpeedKt;
    std::optional<double> trackDeg;
    std::optional<double> airspeedKt;
    std::optional<double> headingDeg;
    std::optional<int> verticalRateFpm;
    std::optional<int> squawk;

    QString hex() const;
    QString icaoHex() const;
    QJsonObject toJson() const;
};

struct DecodeStats {
    quint64 framesChecked = 0;
    quint64 badCrc = 0;
    quint64 corrected = 0;
    quint64 valid = 0;
};

class Decoder {
public:
    bool enableBitFix = true;
    // Validates and decodes one frame (msg holds at least frameBits(df) bits).
    // Returns nullopt for frames failing the CRC / ICAO filter rules.
    std::optional<Message> decode(const uint8_t* msg, qint64 nowMs);
    // Decode a frame given as hex (14 or 28 hex digits), for tests and tools.
    std::optional<Message> decodeHex(const QString& hex, qint64 nowMs);

    IcaoFilter& filter() { return m_filter; }
    DecodeStats& stats() { return m_stats; }

private:
    void decodeExtendedSquitter(Message& m);
    IcaoFilter m_filter;
    DecodeStats m_stats;
};

// Altitude fields
std::optional<int> decodeAc12(uint32_t ac12);
std::optional<int> decodeAc13(uint32_t ac13);

// Builders used by the synthesizer / simulator and tests.
void setParity(uint8_t* msg, int bits);  // writes CRC into the last 24 bits (DF17/18 style)
QByteArray buildIdentification(uint32_t icao, const QString& callsign, int category = 3);
QByteArray buildAirbornePosition(uint32_t icao, int altitudeFt, bool odd, uint32_t latCpr, uint32_t lonCpr);
QByteArray buildVelocity(uint32_t icao, double groundSpeedKt, double trackDeg, int verticalRateFpm);

} // namespace sdrint::adsb
