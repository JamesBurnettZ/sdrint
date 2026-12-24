// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/uat.h"

#include <QJsonObject>
#include <algorithm>
#include <cmath>

namespace sdrint::adsb {

namespace {

constexpr uint64_t kSyncDownlink = 0xEACDDA4E2ULL;
constexpr uint64_t kSyncUplink = 0x153225B1DULL;
constexpr uint64_t kSyncMask = (1ULL << 36) - 1;
constexpr int kSyncBits = 36;
constexpr int kMaxSyncErrors = 4;
constexpr int kUplinkBlocks = 6, kUplinkBlock = 92, kUplinkData = 72;
// enough samples after a sync for the longest frame
constexpr size_t kLook = 2 * size_t(kUatUplinkBits) + 4;
int bitCount(uint64_t v)
{
    int n = 0;
    for (; v; v &= v - 1)
        ++n;
    return n;
}
const char kBase40[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ  ..";

double rawLat(uint32_t raw)
{
    double lat = raw * 360.0 / 16777216.0;
    return lat > 90 ? lat - 180 : lat;
}
double rawLon(uint32_t raw)
{
    double lon = raw * 360.0 / 16777216.0;
    return lon > 180 ? lon - 360 : lon;
}

QString qualifierName(int aq)
{
    switch (aq) {
    case 0: return QStringLiteral("ADS-B");
    case 1: return QStringLiteral("ADS-B (national)");
    case 2: return QStringLiteral("TIS-B");
    case 3: return QStringLiteral("TIS-B (track)");
    case 4: return QStringLiteral("surface vehicle");
    case 5: return QStringLiteral("fixed beacon");
    case 6: return QStringLiteral("ADS-R");
    default: return QStringLiteral("reserved");
    }
}

} // namespace

std::optional<UatReport> parseUatDownlink(const uint8_t* f, int length)
{
    if (length != 18 && length != 34)
        return std::nullopt;
    UatReport u;
    u.payloadType = f[0] >> 3;
    u.addressQualifier = f[0] & 7;
    const uint32_t address = (uint32_t(f[1]) << 16) | (uint32_t(f[2]) << 8) | f[3];
    if (address == 0)
        return std::nullopt;
    const bool icao = u.addressQualifier == 0 || u.addressQualifier == 2 || u.addressQualifier == 6;
    DirectReport& r = u.report;
    r.icao = address | (icao ? 0 : (1u << 24));
    QJsonObject extra{{QStringLiteral("link"), QStringLiteral("UAT")},
                      {QStringLiteral("receiver"), QStringLiteral("uat")},
                      {QStringLiteral("address_type"), qualifierName(u.addressQualifier)},
                      {QStringLiteral("payload_type"), u.payloadType}};

    // state vector
    const uint32_t rlat = (uint32_t(f[4]) << 15) | (uint32_t(f[5]) << 7) | (f[6] >> 1);
    const uint32_t rlon = (uint32_t(f[6] & 1) << 23) | (uint32_t(f[7]) << 15) | (uint32_t(f[8]) << 7) | (f[9] >> 1);
    const int nic = f[11] & 15;
    if (nic != 0 || rlat != 0 || rlon != 0) {
        r.lat = rawLat(rlat);
        r.lon = rawLon(rlon);
        extra.insert(QStringLiteral("nic"), nic);
    }
    const int ralt = (f[10] << 4) | (f[11] >> 4);
    if (ralt != 0) {
        r.altitudeFt = (ralt - 1) * 25 - 1000;
        extra.insert(QStringLiteral("altitude_type"), (f[9] & 1) ? QStringLiteral("geometric") : QStringLiteral("barometric"));
    }
    const int ag = (f[12] >> 6) & 3;
    u.onGround = ag == 2;
    const int rawNs = ((f[12] & 0x1f) << 6) | ((f[13] & 0xfc) >> 2);
    const int rawEw = ((f[13] & 0x03) << 9) | (f[14] << 1) | ((f[15] & 0x80) >> 7);
    if (ag == 0 || ag == 1) {
        std::optional<double> ns, ew;
        if (rawNs & 0x3ff)
            ns = double(((rawNs & 0x3ff) - 1) * (ag == 1 ? 4 : 1) * ((rawNs & 0x400) ? -1 : 1));
        if (rawEw & 0x3ff)
            ew = double(((rawEw & 0x3ff) - 1) * (ag == 1 ? 4 : 1) * ((rawEw & 0x400) ? -1 : 1));
        if (ns && ew) {
            r.groundSpeedKt = std::hypot(*ns, *ew);
            double track = std::atan2(*ew, *ns) * 180 / M_PI;
            if (track < 0)
                track += 360;
            r.trackDeg = track;
        }
        const int rawVv = ((f[15] & 0x7f) << 4) | ((f[16] & 0xf0) >> 4);
        if (rawVv & 0x1ff)
            r.verticalRateFpm = ((rawVv & 0x1ff) - 1) * 64 * ((rawVv & 0x200) ? -1 : 1);
    } else if (ag == 2) {
        if (rawNs & 0x3ff)
            r.groundSpeedKt = double((rawNs & 0x3ff) - 1);
        const int trackType = (rawEw & 0x600) >> 9;
        if (trackType != 0)
            r.trackDeg = (rawEw & 0x1ff) * 360.0 / 512;
        extra.insert(QStringLiteral("on_ground"), true);
    }

    // mode status: call sign or squawk, emitter category, emergency
    if (length == 34 && (u.payloadType == 1 || u.payloadType == 3)) {
        const int v1 = (f[17] << 8) | f[18], v2 = (f[19] << 8) | f[20], v3 = (f[21] << 8) | f[22];
        const int emitter = (v1 / 1600) % 40;
        const int idx[8] = {(v1 / 40) % 40, v1 % 40, (v2 / 1600) % 40, (v2 / 40) % 40, v2 % 40, (v3 / 1600) % 40, (v3 / 40) % 40, v3 % 40};
        QString cs;
        for (int i : idx)
            cs += QLatin1Char(kBase40[i]);
        cs = cs.trimmed();
        if (f[26] & 0x02) {
            if (!cs.isEmpty() && !cs.contains(QLatin1Char('.')))
                r.callsign = cs;
        } else if (cs.size() >= 4) {
            bool ok = true;
            for (int i = 0; i < 4; ++i)
                ok = ok && cs[i] >= QLatin1Char('0') && cs[i] <= QLatin1Char('7');
            if (ok)
                r.squawk = cs.left(4).toInt(nullptr, 10);
        }
        if (emitter > 0 && emitter < 32)
            r.category = QStringLiteral("%1%2").arg(QLatin1Char(char('A' + emitter / 8))).arg(emitter % 8);
        const int em = (f[23] >> 5) & 7;
        if (em)
            u.emergency = em;
        if (em)
            extra.insert(QStringLiteral("emergency"), em);
    }
    r.extra = extra;
    return u;
}

UatUplink parseUatUplink(const uint8_t* d)
{
    UatUplink u;
    if (d[5] & 1) {
        u.lat = rawLat((uint32_t(d[0]) << 15) | (uint32_t(d[1]) << 7) | (d[2] >> 1));
        u.lon = rawLon((uint32_t(d[2] & 1) << 23) | (uint32_t(d[3]) << 15) | (uint32_t(d[4]) << 7) | (d[5] >> 1));
    }
    int pos = 8;
    while (pos + 2 <= kUplinkBlocks * kUplinkData) {
        const int len = (d[pos] << 1) | (d[pos + 1] >> 7);
        if (len == 0)
            break;
        ++u.infoFrames;
        u.infoTypes << (d[pos + 1] & 0x0f);
        pos += 2 + len;
    }
    return u;
}

UatDemod::UatDemod()
    : m_short(0x187, 120, 1, 12, 225), m_long(0x187, 120, 1, 14, 207), m_up(0x187, 120, 1, 20, 163)
{
}

void UatDemod::reset()
{
    m_phi.clear();
    m_last = {1, 0};
    m_scan = 0;
    m_reg[0] = m_reg[1] = 0;
}

void UatDemod::bitsAt(size_t at, int bits, float centre, uint8_t* out) const
{
    std::fill(out, out + bits / 8, uint8_t(0));
    for (int k = 0; k < bits; ++k)
        if (m_phi[at + 2 * size_t(k)] > centre)
            out[k >> 3] |= uint8_t(0x80 >> (k & 7));
}

bool UatDemod::tryDownlink(size_t at, float centre)
{
    uint8_t raw[48], buf[48];
    bitsAt(at, kUatLongBits, centre, raw);
    std::copy(raw, raw + 48, buf);
    int c = m_long.decode(buf);
    if (c >= 0 && c <= 7 && (buf[0] >> 3) != 0) {
        if (auto r = parseUatDownlink(buf, 34)) {
            if (m_downlink)
                m_downlink(*r, c);
            return true;
        }
    }
    std::copy(raw, raw + 30, buf);
    c = m_short.decode(buf);
    if (c >= 0 && c <= 6 && (buf[0] >> 3) == 0) {
        if (auto r = parseUatDownlink(buf, 18)) {
            if (m_downlink)
                m_downlink(*r, c);
            return true;
        }
    }
    return false;
}

bool UatDemod::tryUplink(size_t at, float centre)
{
    uint8_t raw[kUatUplinkBits / 8];
    bitsAt(at, kUatUplinkBits, centre, raw);
    uint8_t data[kUplinkBlocks * kUplinkData];
    int total = 0;
    for (int b = 0; b < kUplinkBlocks; ++b) {
        uint8_t blk[kUplinkBlock];
        for (int p = 0; p < kUplinkBlock; ++p)
            blk[p] = raw[p * kUplinkBlocks + b];   // interleaved
        const int c = m_up.decode(blk);
        if (c < 0 || c > 10)
            return false;
        total += c;
        std::copy(blk, blk + kUplinkData, data + b * kUplinkData);
    }
    if (m_uplink)
        m_uplink(parseUatUplink(data), total);
    return true;
}

void UatDemod::process(const dsp::cf* x, size_t n)
{
    const size_t old = m_phi.size();
    m_phi.resize(old + n);
    for (size_t i = 0; i < n; ++i) {
        const dsp::cf d = x[i] * std::conj(m_last);
        m_phi[old + i] = std::atan2(d.imag(), d.real());
        m_last = x[i];
    }
    while (m_scan + kLook < m_phi.size()) {
        const size_t j = m_scan;
        uint64_t& reg = m_reg[j & 1];
        reg = ((reg << 1) | (m_phi[j] > 0 ? 1 : 0)) & kSyncMask;
        ++m_scan;
        if (j < 2 * kSyncBits)
            continue;
        const int dl = bitCount(reg ^ kSyncDownlink), ul = bitCount(reg ^ kSyncUplink);
        if (dl > kMaxSyncErrors && ul > kMaxSyncErrors)
            continue;
        // the decision level: half-way between the sync's ones and zeros
        const uint64_t sync = dl <= kMaxSyncErrors ? kSyncDownlink : kSyncUplink;
        double one = 0, zero = 0;
        int nOne = 0, nZero = 0;
        for (int k = 0; k < kSyncBits; ++k) {
            const float v = m_phi[j - 2 * size_t(kSyncBits - 1 - k)];
            if ((sync >> (kSyncBits - 1 - k)) & 1)
                one += v, ++nOne;
            else
                zero += v, ++nZero;
        }
        const float centre = float((one / nOne + zero / nZero) / 2);
        const bool ok = dl <= kMaxSyncErrors ? tryDownlink(j + 2, centre) : tryUplink(j + 2, centre);
        if (!ok) {
            ++m_bad;
            continue;
        }
        m_scan = j + 2 + 2 * size_t(dl <= kMaxSyncErrors ? kUatShortBits : kUatUplinkBits);
        m_reg[0] = m_reg[1] = 0;
    }
    // keep what the next sync may still need (an even amount goes: the two registers keep their samples)
    if (m_scan > 2 * kLook) {
        const size_t drop = (m_scan - 2 * kSyncBits - 8) & ~size_t(1);
        m_phi.erase(m_phi.begin(), m_phi.begin() + std::ptrdiff_t(drop));
        m_scan -= drop;
    }
}

// ------------------------------------------------------------ for the tests

namespace {
void appendBits(std::vector<uint8_t>& out, uint64_t v, int bits)
{
    for (int i = bits - 1; i >= 0; --i)
        out.push_back(uint8_t((v >> i) & 1));
}
void appendBytes(std::vector<uint8_t>& out, const uint8_t* b, int n)
{
    for (int i = 0; i < n; ++i)
        appendBits(out, b[i], 8);
}
} // namespace

std::vector<uint8_t> uatTestDownlinkBits(const QByteArray& payload)
{
    const bool lng = payload.size() == 34;
    decode::ReedSolomon rs(0x187, 120, 1, lng ? 14 : 12, lng ? 207 : 225);
    std::vector<uint8_t> frame(size_t(rs.length()));
    std::copy(payload.begin(), payload.end(), frame.begin());
    rs.encode(frame.data(), frame.data() + rs.dataLength());
    std::vector<uint8_t> bits;
    appendBits(bits, kSyncDownlink, kSyncBits);
    appendBytes(bits, frame.data(), int(frame.size()));
    return bits;
}

std::vector<uint8_t> uatTestUplinkBits(const QByteArray& data)
{
    decode::ReedSolomon rs(0x187, 120, 1, 20, 163);
    uint8_t raw[kUatUplinkBits / 8];
    for (int b = 0; b < kUplinkBlocks; ++b) {
        uint8_t blk[kUplinkBlock];
        for (int p = 0; p < kUplinkData; ++p)
            blk[p] = uint8_t(data[b * kUplinkData + p]);
        rs.encode(blk, blk + kUplinkData);
        for (int p = 0; p < kUplinkBlock; ++p)
            raw[p * kUplinkBlocks + b] = blk[p];
    }
    std::vector<uint8_t> bits;
    appendBits(bits, kSyncUplink, kSyncBits);
    appendBytes(bits, raw, int(sizeof raw));
    return bits;
}

QByteArray uatTestLongFrame(uint32_t address, double lat, double lon, int altitudeFt, double nsKt, double ewKt,
                            const QString& callsign, int emitter)
{
    QByteArray b(34, '\0');
    auto f = [&b](int i) -> char& { return b[i]; };
    f(0) = char((1 << 3) | 0);
    f(1) = char(address >> 16), f(2) = char(address >> 8), f(3) = char(address);
    const uint32_t rl = uint32_t(std::lround((lat < 0 ? lat + 180 : lat) * 16777216.0 / 360)) & 0x7FFFFF;
    const uint32_t rn = uint32_t(std::lround((lon < 0 ? lon + 360 : lon) * 16777216.0 / 360)) & 0xFFFFFF;
    f(4) = char(rl >> 15), f(5) = char(rl >> 7), f(6) = char(((rl & 0x7f) << 1) | (rn >> 23));
    f(7) = char(rn >> 15), f(8) = char(rn >> 7), f(9) = char((rn & 0x7f) << 1);
    const int ra = (altitudeFt + 1000) / 25 + 1;
    f(10) = char(ra >> 4);
    f(11) = char(((ra & 15) << 4) | 8);   // NIC 8
    const int ns = (nsKt < 0 ? 0x400 : 0) | (int(std::lround(std::abs(nsKt))) + 1);
    const int ew = (ewKt < 0 ? 0x400 : 0) | (int(std::lround(std::abs(ewKt))) + 1);
    f(12) = char(ns >> 6);   // airborne, subsonic
    f(13) = char(((ns & 0x3f) << 2) | (ew >> 9));
    f(14) = char(ew >> 1);
    f(15) = char((ew & 1) << 7);
    QString cs = callsign.leftJustified(8, QLatin1Char(' '), true);
    auto at = [&cs](int i) { return int(QByteArray(kBase40).indexOf(cs[i].toLatin1())); };
    const int v1 = emitter * 1600 + at(0) * 40 + at(1);
    const int v2 = at(2) * 1600 + at(3) * 40 + at(4);
    const int v3 = at(5) * 1600 + at(6) * 40 + at(7);
    f(17) = char(v1 >> 8), f(18) = char(v1), f(19) = char(v2 >> 8), f(20) = char(v2), f(21) = char(v3 >> 8), f(22) = char(v3);
    f(26) = 0x02;   // a call sign
    return b;
}

} // namespace sdrint::adsb
