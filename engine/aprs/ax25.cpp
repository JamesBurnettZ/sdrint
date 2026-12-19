// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "aprs/ax25.h"

namespace sdrint::aprs {

uint16_t crc16X25(const uint8_t* data, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc & 1) ? uint16_t((crc >> 1) ^ 0x8408) : uint16_t(crc >> 1);
    }
    return uint16_t(crc ^ 0xFFFF);
}

bool checkFcs(const QByteArray& f)
{
    if (f.size() < 3)
        return false;
    const uint16_t crc = crc16X25(reinterpret_cast<const uint8_t*>(f.constData()), size_t(f.size() - 2));
    const uint16_t fcs = uint16_t(uint8_t(f[f.size() - 2]) | (uint8_t(f[f.size() - 1]) << 8));
    return crc == fcs;
}

QByteArray appendFcs(const QByteArray& frame)
{
    const uint16_t crc = crc16X25(frame);
    QByteArray out = frame;
    out.append(char(crc & 0xFF));
    out.append(char(crc >> 8));
    return out;
}

QString Ax25Address::toString() const
{
    QString s = call;
    if (ssid)
        s += QLatin1Char('-') + QString::number(ssid);
    if (hBit)
        s += QLatin1Char('*');
    return s;
}

QStringList Ax25Frame::path() const
{
    QStringList p;
    for (const Ax25Address& a : digis)
        p << a.toString();
    return p;
}

QString Ax25Frame::tnc2() const
{
    QString s = source() + QLatin1Char('>') + destination();
    for (const QString& d : path())
        s += QLatin1Char(',') + d;
    return s + QLatin1Char(':') + QString::fromLatin1(info);
}

namespace {
bool parseAddress(const uint8_t* p, Ax25Address& a)
{
    QString call;
    for (int i = 0; i < 6; ++i) {
        const char c = char(p[i] >> 1);
        if (p[i] & 1)
            return false;   // extension bit set inside the callsign
        if (c == ' ')
            continue;
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')))
            return false;
        call += QLatin1Char(c);
    }
    if (call.isEmpty())
        return false;
    a.call = call;
    a.ssid = (p[6] >> 1) & 0x0F;
    a.hBit = (p[6] & 0x80) != 0;
    return true;
}

void putAddress(QByteArray& out, const QString& text, bool last, bool hBit, bool cmdBit)
{
    QString t = text;
    bool h = hBit;
    if (t.endsWith(QLatin1Char('*'))) {
        t.chop(1);
        h = true;
    }
    const QString call = t.section(QLatin1Char('-'), 0, 0).toUpper().left(6);
    const int ssid = t.contains(QLatin1Char('-')) ? t.section(QLatin1Char('-'), 1, 1).toInt() : 0;
    for (int i = 0; i < 6; ++i) {
        const char c = i < call.size() ? call[i].toLatin1() : ' ';
        out.append(char(uint8_t(c) << 1));
    }
    uint8_t s = uint8_t(0x60 | ((ssid & 0x0F) << 1));
    if (h || cmdBit)
        s |= 0x80;
    if (last)
        s |= 0x01;
    out.append(char(s));
}
} // namespace

std::optional<Ax25Frame> parseAx25(const QByteArray& f)
{
    const auto* p = reinterpret_cast<const uint8_t*>(f.constData());
    const int n = int(f.size());
    if (n < 15)
        return std::nullopt;
    Ax25Frame fr;
    if (!parseAddress(p, fr.dest) || !parseAddress(p + 7, fr.src))
        return std::nullopt;
    fr.dest.hBit = false;   // C bits on dest/src are command/response, not "repeated"
    fr.src.hBit = false;
    int pos = 14;
    bool last = (p[13] & 1) != 0;
    while (!last) {
        if (pos + 7 > n || fr.digis.size() >= 8)
            return std::nullopt;
        Ax25Address d;
        if (!parseAddress(p + pos, d))
            return std::nullopt;
        fr.digis.append(d);
        last = (p[pos + 6] & 1) != 0;
        pos += 7;
    }
    if (pos >= n)
        return std::nullopt;
    fr.control = p[pos++];
    const bool isUi = (fr.control & 0xEF) == 0x03;
    const bool isI = (fr.control & 0x01) == 0;
    if (isUi || isI) {
        if (pos >= n)
            return std::nullopt;
        fr.pid = p[pos++];
    }
    fr.info = f.mid(pos);
    return fr;
}

QByteArray buildAx25Ui(const QString& src, const QString& dest, const QStringList& path, const QByteArray& info)
{
    QByteArray out;
    putAddress(out, dest, false, false, true);
    putAddress(out, src, path.isEmpty(), false, false);
    for (int i = 0; i < path.size(); ++i)
        putAddress(out, path[i], i == path.size() - 1, false, false);
    out.append(char(0x03));
    out.append(char(0xF0));
    out.append(info);
    return out;
}

void HdlcDecoder::reset()
{
    m_pattern = 0;
    m_collecting = false;
    m_ones = 0;
    m_nbits = 0;
    m_cur = 0;
    m_buf.clear();
}

void HdlcDecoder::pushDataBit(int bit)
{
    m_pattern = uint8_t((m_pattern >> 1) | (bit ? 0x80 : 0));
    if (m_pattern == 0x7E) {         // flag (bits arrive LSB first)
        if (m_collecting)
            endOfFrame();
        m_collecting = true;
        m_ones = 0;
        m_nbits = 0;
        m_cur = 0;
        m_buf.clear();
        return;
    }
    if (!m_collecting)
        return;
    if (bit) {
        if (++m_ones >= 7) {         // abort / idle
            m_collecting = false;
            m_buf.clear();
            m_nbits = 0;
            return;
        }
    } else {
        if (m_ones == 5) {           // stuffed zero
            m_ones = 0;
            return;
        }
        m_ones = 0;
    }
    m_cur = uint8_t((m_cur >> 1) | (bit ? 0x80 : 0));
    if ((++m_nbits & 7) == 0) {
        m_buf.append(char(m_cur));
        if (m_buf.size() > 400) {    // longer than any AX.25 frame
            m_collecting = false;
            m_buf.clear();
            m_nbits = 0;
        }
    }
}

void HdlcDecoder::endOfFrame()
{
    // The first 7 bits of the closing flag were collected as data bits.
    const int dataBits = m_nbits - 7;
    if (dataBits <= 0 || (dataBits & 7) != 0)
        return;
    const int nbytes = dataBits / 8;
    if (nbytes < 17)
        return;
    ++framesDetected;
    const QByteArray frame = m_buf.left(nbytes);
    if (!checkFcs(frame)) {
        ++badCrc;
        return;
    }
    ++validFrames;
    if (m_cb)
        m_cb(frame.left(nbytes - 2));
}

std::vector<uint8_t> hdlcEncode(const QByteArray& f, int leadFlags, int tailFlags)
{
    std::vector<uint8_t> dataBits;
    auto flag = [&] {
        for (int b = 0; b < 8; ++b)
            dataBits.push_back((0x7E >> b) & 1);
    };
    for (int i = 0; i < leadFlags; ++i)
        flag();
    int ones = 0;
    for (char ch : f) {
        const uint8_t c = uint8_t(ch);
        for (int b = 0; b < 8; ++b) {
            const int bit = (c >> b) & 1;
            dataBits.push_back(uint8_t(bit));
            if (bit) {
                if (++ones == 5) {
                    dataBits.push_back(0);
                    ones = 0;
                }
            } else {
                ones = 0;
            }
        }
    }
    for (int i = 0; i < tailFlags; ++i)
        flag();
    // NRZI: a 0 toggles the tone, a 1 keeps it
    std::vector<uint8_t> tones;
    tones.reserve(dataBits.size());
    int tone = 1;
    for (uint8_t b : dataBits) {
        if (!b)
            tone ^= 1;
        tones.push_back(uint8_t(tone));
    }
    return tones;
}

} // namespace sdrint::aprs
