// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace sdrint::aprs {

// CRC-16 as used by AX.25 / HDLC (X.25, reflected poly 0x8408, init 0xFFFF,
// final XOR 0xFFFF). The FCS is transmitted low byte first.
uint16_t crc16X25(const uint8_t* data, size_t n);
inline uint16_t crc16X25(const QByteArray& b)
{
    return crc16X25(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
}
// True if the last two bytes are a valid FCS for the rest.
bool checkFcs(const QByteArray& frameWithFcs);
QByteArray appendFcs(const QByteArray& frame);

struct Ax25Address {
    QString call;
    int ssid = 0;
    bool hBit = false;   // "has been repeated" for digipeaters
    QString toString() const;
};

struct Ax25Frame {
    Ax25Address dest;
    Ax25Address src;
    QList<Ax25Address> digis;
    uint8_t control = 0;
    int pid = -1;
    QByteArray info;

    QString source() const { return src.toString(); }
    QString destination() const { return dest.toString(); }
    QStringList path() const;
    QString tnc2() const;   // "SRC>DEST,PATH:info"
};

// Parses an AX.25 frame without FCS.
std::optional<Ax25Frame> parseAx25(const QByteArray& frame);
// Builds a UI frame (control 0x03, PID 0xF0) without FCS.
QByteArray buildAx25Ui(const QString& src, const QString& dest, const QStringList& path, const QByteArray& info);

// Bit-level HDLC receiver: NRZI decoding, flag detection, bit unstuffing and
// FCS validation. Feed one demodulated line bit (tone: 1 = mark) at a time.
class HdlcDecoder {
public:
    using FrameCallback = std::function<void(const QByteArray& frameNoFcs)>;
    void setCallback(FrameCallback cb) { m_cb = std::move(cb); }

    void pushLineBit(int toneBit)
    {
        const int bit = (toneBit == m_lastTone) ? 1 : 0;   // NRZI
        m_lastTone = toneBit;
        pushDataBit(bit);
    }
    void pushDataBit(int bit);
    bool inFrame() const { return m_collecting && m_nbits > 8; }
    void reset();

    quint64 framesDetected = 0;   // byte-aligned flag-delimited candidates
    quint64 badCrc = 0;
    quint64 validFrames = 0;

private:
    void endOfFrame();
    FrameCallback m_cb;
    int m_lastTone = 0;
    uint8_t m_pattern = 0;
    bool m_collecting = false;
    int m_ones = 0;
    int m_nbits = 0;
    uint8_t m_cur = 0;
    QByteArray m_buf;
};

// HDLC transmit side for the test synthesizer and simulator: frame (with FCS)
// to a line-bit (tone) sequence with flags, bit stuffing and NRZI.
std::vector<uint8_t> hdlcEncode(const QByteArray& frameWithFcs, int leadFlags = 30, int tailFlags = 4);

} // namespace sdrint::aprs
