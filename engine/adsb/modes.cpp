// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/modes.h"
#include "adsb/category.h"

#include <QHash>
#include <cmath>
#include <cstring>

namespace sdrint::adsb {

namespace {

constexpr uint32_t kPoly = 0xFFF409;

struct CrcTable {
    uint32_t t[256];
    CrcTable()
    {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i << 16;
            for (int k = 0; k < 8; ++k)
                c = (c & 0x800000) ? ((c << 1) ^ kPoly) : (c << 1);
            t[i] = c & 0xFFFFFF;
        }
    }
};
const CrcTable& crcTable()
{
    static const CrcTable t;
    return t;
}

// Syndrome of a single flipped bit at each position of a 112-bit frame.
struct FixTable {
    QHash<uint32_t, int> bySyndrome;
    FixTable()
    {
        for (int i = 0; i < kLongBits; ++i) {
            uint8_t m[14] = {};
            m[i / 8] = uint8_t(0x80 >> (i % 8));
            bySyndrome.insert(syndrome(m, kLongBits), i);
        }
    }
};
const FixTable& fixTable()
{
    static const FixTable t;
    return t;
}

void putBits(uint8_t* msg, int first, int last, uint32_t value)
{
    for (int b = last; b >= first; --b) {
        const int i = b - 1;
        if (value & 1)
            msg[i / 8] |= uint8_t(0x80 >> (i % 8));
        else
            msg[i / 8] &= uint8_t(~(0x80 >> (i % 8)));
        value >>= 1;
    }
}

const char* kCallsignChars = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";

int gillhamToAltitude(uint32_t ac13);

} // namespace

uint32_t crc24(const uint8_t* data, int nbytes)
{
    const CrcTable& t = crcTable();
    uint32_t crc = 0;
    for (int i = 0; i < nbytes; ++i)
        crc = ((crc << 8) ^ t.t[((crc >> 16) ^ data[i]) & 0xFF]) & 0xFFFFFF;
    return crc;
}

uint32_t syndrome(const uint8_t* msg, int bitsLen)
{
    const int n = bitsLen / 8;
    const uint32_t parity = (uint32_t(msg[n - 3]) << 16) | (uint32_t(msg[n - 2]) << 8) | msg[n - 1];
    return crc24(msg, n - 3) ^ parity;
}

int frameBits(int df)
{
    return df >= 16 ? kLongBits : kShortBits;
}

int fixSingleBit(uint8_t* msg, uint32_t syn)
{
    const auto& t = fixTable().bySyndrome;
    auto it = t.constFind(syn);
    if (it == t.cend())
        return -1;
    const int i = it.value();
    if (i < 5)
        return -1;   // never "fix" the DF field
    msg[i / 8] ^= uint8_t(0x80 >> (i % 8));
    return i;
}

uint32_t bits(const uint8_t* msg, int first, int last)
{
    uint32_t v = 0;
    for (int b = first; b <= last; ++b) {
        const int i = b - 1;
        v = (v << 1) | ((msg[i / 8] >> (7 - i % 8)) & 1);
    }
    return v;
}

bool IcaoFilter::contains(uint32_t icao, qint64 nowMs) const
{
    auto it = m_seen.constFind(icao);
    return it != m_seen.cend() && nowMs - it.value() <= m_ttl;
}

void IcaoFilter::expire(qint64 nowMs)
{
    for (auto it = m_seen.begin(); it != m_seen.end();) {
        if (nowMs - it.value() > m_ttl)
            it = m_seen.erase(it);
        else
            ++it;
    }
}

std::optional<int> decodeAc12(uint32_t ac12)
{
    if (ac12 == 0)
        return std::nullopt;
    if (ac12 & 0x10) {   // Q bit: 25 ft resolution
        const uint32_t n = ((ac12 & 0xFE0) >> 1) | (ac12 & 0x0F);
        return int(n) * 25 - 1000;
    }
    // Gillham (100 ft): convert the 12-bit field to the 13-bit layout (M=0)
    const uint32_t ac13 = ((ac12 & 0xFC0) << 1) | (ac12 & 0x3F);
    const int alt = gillhamToAltitude(ac13);
    if (alt < -1200)
        return std::nullopt;
    return alt;
}

std::optional<int> decodeAc13(uint32_t ac13)
{
    if (ac13 == 0)
        return std::nullopt;
    if (ac13 & 0x40)          // M bit: metric, rarely used
        return std::nullopt;
    if (ac13 & 0x10) {        // Q bit
        const uint32_t n = ((ac13 & 0x1F80) >> 2) | ((ac13 & 0x20) >> 1) | (ac13 & 0x0F);
        return int(n) * 25 - 1000;
    }
    const int alt = gillhamToAltitude(ac13);
    if (alt < -1200)
        return std::nullopt;
    return alt;
}

namespace {
// Gillham gray code (C1 A1 C2 A2 C4 A4 M B1 Q B2 D2 B4 D4 in the 13-bit field).
int gillhamToAltitude(uint32_t ac13)
{
    const int c1 = (ac13 >> 12) & 1, a1 = (ac13 >> 11) & 1, c2 = (ac13 >> 10) & 1, a2 = (ac13 >> 9) & 1;
    const int c4 = (ac13 >> 8) & 1, a4 = (ac13 >> 7) & 1, b1 = (ac13 >> 5) & 1;
    const int b2 = (ac13 >> 3) & 1, d2 = (ac13 >> 2) & 1, b4 = (ac13 >> 1) & 1, d4 = ac13 & 1;
    // 500 ft gray code: D2 D4 A1 A2 A4 B1 B2 B4
    int gray500 = (d2 << 7) | (d4 << 6) | (a1 << 5) | (a2 << 4) | (a4 << 3) | (b1 << 2) | (b2 << 1) | b4;
    int n500 = 0;
    for (int g = gray500; g; g >>= 1)
        n500 ^= g;
    // 100 ft code: C1 C2 C4 (gray-like: 1,3,2,6,4)
    const int gray100 = (c1 << 2) | (c2 << 1) | c4;
    int n100;
    switch (gray100) {
    case 1: n100 = 0; break;
    case 3: n100 = 1; break;
    case 2: n100 = 2; break;
    case 6: n100 = 3; break;
    case 4: n100 = 4; break;
    default: return -9999;
    }
    if (n500 & 1)
        n100 = 4 - n100;
    return n500 * 500 + n100 * 100 - 1200;
}
} // namespace

QString Message::hex() const
{
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(raw), bits / 8).toHex().toUpper());
}

QString Message::icaoHex() const
{
    return QStringLiteral("%1").arg(icao, 6, 16, QLatin1Char('0')).toUpper();
}

QJsonObject Message::toJson() const
{
    QJsonObject o;
    o.insert(QStringLiteral("df"), df);
    o.insert(QStringLiteral("icao"), icaoHex());
    o.insert(QStringLiteral("raw"), hex());
    if (typeCode >= 0)
        o.insert(QStringLiteral("tc"), typeCode);
    if (correctedBit >= 0)
        o.insert(QStringLiteral("corrected_bit"), correctedBit);
    if (!callsign.isEmpty())
        o.insert(QStringLiteral("callsign"), callsign);
    if (!category.isEmpty())
        o.insert(QStringLiteral("category"), category);
    if (altitudeFt)
        o.insert(QStringLiteral("altitude_ft"), *altitudeFt);
    if (cpr) {
        o.insert(QStringLiteral("cpr_odd"), cpr->odd);
        o.insert(QStringLiteral("cpr_lat"), int(cpr->lat));
        o.insert(QStringLiteral("cpr_lon"), int(cpr->lon));
    }
    if (groundSpeedKt)
        o.insert(QStringLiteral("ground_speed_kt"), *groundSpeedKt);
    if (trackDeg)
        o.insert(QStringLiteral("track_deg"), *trackDeg);
    if (airspeedKt)
        o.insert(QStringLiteral("airspeed_kt"), *airspeedKt);
    if (headingDeg)
        o.insert(QStringLiteral("heading_deg"), *headingDeg);
    if (verticalRateFpm)
        o.insert(QStringLiteral("vertical_rate_fpm"), *verticalRateFpm);
    if (squawk)
        o.insert(QStringLiteral("squawk"), QStringLiteral("%1").arg(*squawk, 4, 10, QLatin1Char('0')));
    return o;
}

void Decoder::decodeExtendedSquitter(Message& m)
{
    const uint8_t* msg = m.raw;
    const int tc = int(bits(msg, 33, 37));
    m.typeCode = tc;
    if (tc >= 1 && tc <= 4) {
        QString cs;
        for (int i = 0; i < 8; ++i)
            cs += QLatin1Char(kCallsignChars[bits(msg, 41 + i * 6, 46 + i * 6)]);
        cs.remove(QLatin1Char('#'));
        m.callsign = cs.trimmed();
        m.category = emitterCategoryCode(tc, int(bits(msg, 38, 40)));
    } else if ((tc >= 9 && tc <= 18) || (tc >= 20 && tc <= 22)) {
        const uint32_t ac12 = bits(msg, 41, 52);
        if (tc >= 20) {
            if (ac12)
                m.altitudeFt = int(std::lround(ac12 / 0.3048));   // GNSS height in metres
            m.gnssAltitude = true;
        } else {
            m.altitudeFt = decodeAc12(ac12);
        }
        CprFrame f;
        f.odd = bits(msg, 54, 54) != 0;
        f.lat = bits(msg, 55, 71);
        f.lon = bits(msg, 72, 88);
        m.cpr = f;
    } else if (tc == 19) {
        const int st = int(bits(msg, 38, 40));
        if (st == 1 || st == 2) {
            const int dew = int(bits(msg, 46, 46));
            const int vew = int(bits(msg, 47, 56));
            const int dns = int(bits(msg, 57, 57));
            const int vns = int(bits(msg, 58, 67));
            if (vew && vns) {
                const int mult = st == 2 ? 4 : 1;
                const double vx = (dew ? -1 : 1) * double(vew - 1) * mult;
                const double vy = (dns ? -1 : 1) * double(vns - 1) * mult;
                m.groundSpeedKt = std::sqrt(vx * vx + vy * vy);
                double trk = std::atan2(vx, vy) * 180.0 / M_PI;
                if (trk < 0)
                    trk += 360.0;
                m.trackDeg = trk;
            }
        } else if (st == 3 || st == 4) {
            if (bits(msg, 46, 46))
                m.headingDeg = bits(msg, 47, 56) * 360.0 / 1024.0;
            const int as = int(bits(msg, 58, 67));
            if (as)
                m.airspeedKt = double(as - 1) * (st == 4 ? 4 : 1);
        }
        const int svr = int(bits(msg, 69, 69));
        const int vr = int(bits(msg, 70, 78));
        if (vr)
            m.verticalRateFpm = (svr ? -1 : 1) * (vr - 1) * 64;
    }
}

std::optional<Message> Decoder::decode(const uint8_t* in, qint64 nowMs)
{
    Message m;
    m.df = in[0] >> 3;
    m.bits = frameBits(m.df);
    std::memcpy(m.raw, in, size_t(m.bits / 8));
    ++m_stats.framesChecked;

    const uint32_t syn = syndrome(m.raw, m.bits);
    switch (m.df) {
    case 19:   // military extended squitter: AF=0 carries the same ADS-B content as DF17
        if (syn != 0) {
            ++m_stats.badCrc;
            return std::nullopt;
        }
        m.icao = bits(m.raw, 9, 32);
        m_filter.add(m.icao, nowMs);
        if (bits(m.raw, 6, 8) == 0)
            decodeExtendedSquitter(m);
        break;
    case 17:
    case 18: {
        if (syn != 0) {
            if (!enableBitFix || m.df != 17) {
                ++m_stats.badCrc;
                return std::nullopt;
            }
            m.correctedBit = fixSingleBit(m.raw, syn);
            if (m.correctedBit < 0) {
                ++m_stats.badCrc;
                return std::nullopt;
            }
            ++m_stats.corrected;
        }
        m.icao = bits(m.raw, 9, 32);
        if (m.df == 18 && bits(m.raw, 6, 8) > 1) {
            // DF18 with CF other than 0/1 is not an ADS-B airborne report (TIS-B etc.)
            ++m_stats.valid;
            m_filter.add(m.icao, nowMs);
            return m;
        }
        m_filter.add(m.icao, nowMs);
        decodeExtendedSquitter(m);
        break;
    }
    case 11: {
        m.icao = bits(m.raw, 9, 32);
        if (syn == 0) {
            m_filter.add(m.icao, nowMs);
        } else if ((syn & ~0x7Fu) != 0 || !m_filter.contains(m.icao, nowMs)) {
            ++m_stats.badCrc;
            return std::nullopt;
        }
        break;
    }
    case 0:
    case 4:
    case 5:
    case 16:
    case 20:
    case 21: {
        // address/parity: the syndrome is the aircraft address
        if (!m_filter.contains(syn, nowMs)) {
            ++m_stats.badCrc;
            return std::nullopt;
        }
        m.icao = syn;
        if (m.df == 0 || m.df == 4 || m.df == 16 || m.df == 20)
            m.altitudeFt = decodeAc13(bits(m.raw, 20, 32));
        else {
            // identity (squawk): C1 A1 C2 A2 C4 A4 X B1 D1 B2 D2 B4 D4
            const uint32_t id = bits(m.raw, 20, 32);
            const int a = ((id >> 11) & 1) | (((id >> 9) & 1) << 1) | (((id >> 7) & 1) << 2);
            const int b = ((id >> 5) & 1) | (((id >> 3) & 1) << 1) | (((id >> 1) & 1) << 2);
            const int c = ((id >> 12) & 1) | (((id >> 10) & 1) << 1) | (((id >> 8) & 1) << 2);
            const int d = ((id >> 4) & 1) | (((id >> 2) & 1) << 1) | ((id & 1) << 2);
            m.squawk = a * 1000 + b * 100 + c * 10 + d;
        }
        break;
    }
    default:
        ++m_stats.badCrc;
        return std::nullopt;
    }
    ++m_stats.valid;
    return m;
}

std::optional<Message> Decoder::decodeHex(const QString& hex, qint64 nowMs)
{
    const QByteArray b = QByteArray::fromHex(hex.toLatin1());
    if (b.size() != 7 && b.size() != 14)
        return std::nullopt;
    uint8_t buf[14] = {};
    std::memcpy(buf, b.constData(), size_t(b.size()));
    if (frameBits(buf[0] >> 3) / 8 != b.size())
        return std::nullopt;
    return decode(buf, nowMs);
}

void setParity(uint8_t* msg, int bitsLen)
{
    const int n = bitsLen / 8;
    const uint32_t crc = crc24(msg, n - 3);
    msg[n - 3] = uint8_t(crc >> 16);
    msg[n - 2] = uint8_t(crc >> 8);
    msg[n - 1] = uint8_t(crc);
}

namespace {
QByteArray es(uint32_t icao)
{
    QByteArray m(14, 0);
    uint8_t* p = reinterpret_cast<uint8_t*>(m.data());
    putBits(p, 1, 5, 17);
    putBits(p, 6, 8, 5);     // capability: airborne
    putBits(p, 9, 32, icao);
    return m;
}
void finish(QByteArray& m)
{
    setParity(reinterpret_cast<uint8_t*>(m.data()), kLongBits);
}
} // namespace

QByteArray buildIdentification(uint32_t icao, const QString& callsign, int category)
{
    QByteArray m = es(icao);
    uint8_t* p = reinterpret_cast<uint8_t*>(m.data());
    putBits(p, 33, 37, 4);
    putBits(p, 38, 40, uint32_t(category));
    const QString cs = callsign.toUpper().leftJustified(8, QLatin1Char(' '), true);
    for (int i = 0; i < 8; ++i) {
        const char c = cs[i].toLatin1();
        uint32_t code = 32;
        if (c >= 'A' && c <= 'Z')
            code = uint32_t(c - 'A' + 1);
        else if (c >= '0' && c <= '9')
            code = uint32_t(48 + c - '0');
        putBits(p, 41 + i * 6, 46 + i * 6, code);
    }
    finish(m);
    return m;
}

QByteArray buildAirbornePosition(uint32_t icao, int altitudeFt, bool odd, uint32_t latCpr, uint32_t lonCpr)
{
    QByteArray m = es(icao);
    uint8_t* p = reinterpret_cast<uint8_t*>(m.data());
    putBits(p, 33, 37, 11);
    const int n = std::max(0, (altitudeFt + 1000 + 12) / 25);
    const uint32_t ac12 = ((uint32_t(n) & 0x7F0) << 1) | 0x10 | (uint32_t(n) & 0x0F);
    putBits(p, 41, 52, ac12);
    putBits(p, 54, 54, odd ? 1 : 0);
    putBits(p, 55, 71, latCpr & 0x1FFFF);
    putBits(p, 72, 88, lonCpr & 0x1FFFF);
    finish(m);
    return m;
}

QByteArray buildVelocity(uint32_t icao, double gsKt, double trackDeg, int vrFpm)
{
    QByteArray m = es(icao);
    uint8_t* p = reinterpret_cast<uint8_t*>(m.data());
    putBits(p, 33, 37, 19);
    putBits(p, 38, 40, 1);
    const double rad = trackDeg * M_PI / 180.0;
    const double vx = gsKt * std::sin(rad), vy = gsKt * std::cos(rad);
    const int vew = std::min(1022, int(std::lround(std::fabs(vx)))) + 1;
    const int vns = std::min(1022, int(std::lround(std::fabs(vy)))) + 1;
    putBits(p, 46, 46, vx < 0 ? 1 : 0);
    putBits(p, 47, 56, uint32_t(vew));
    putBits(p, 57, 57, vy < 0 ? 1 : 0);
    putBits(p, 58, 67, uint32_t(vns));
    putBits(p, 68, 68, 1);   // baro vertical rate source
    putBits(p, 69, 69, vrFpm < 0 ? 1 : 0);
    const int vr = std::min(510, int(std::lround(std::abs(vrFpm) / 64.0))) + 1;
    putBits(p, 70, 78, uint32_t(vr));
    finish(m);
    return m;
}

} // namespace sdrint::adsb
