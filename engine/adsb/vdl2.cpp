// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/vdl2.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace sdrint::adsb {

namespace {

// the training sequence: each symbol's phase, in units of pi/4
constexpr int kPreamble[16] = {0, 3, -3, 1, 1, 2, 0, 4, -3, 4, -2, 3, 1, -2, -3, 0};
constexpr int kPreambleSymbols = 16;
constexpr int kGray[8] = {0, 1, 3, 2, 6, 7, 5, 4};   // phase step (pi/4) -> three bits
constexpr int kHeaderBits = 25;
constexpr int kHeaderSymbols = 9;
constexpr int kRsK = 249;
constexpr double kSyncThreshold = 0.25;   // mean square phase error of the training sequence, rad^2
constexpr uint32_t kHeaderH[5] = {0b0000000011111111111110000, 0b0011111100001111111101000, 0b1100011100110000111100100,
                                  0b1101101101010011001100010, 0b0110100111100101010100001};

double wrapPi(double a)
{
    while (a > M_PI)
        a -= 2 * M_PI;
    while (a < -M_PI)
        a += 2 * M_PI;
    return a;
}

int parity(uint32_t v)
{
    int p = 0;
    for (; v; v &= v - 1)
        p ^= 1;
    return p;
}

int headerSyndrome(uint32_t r)
{
    int s = 0;
    for (int i = 0; i < 5; ++i)
        s |= parity(r & kHeaderH[i]) << (4 - i);
    return s;
}

// syndrome -> the one bit that is wrong (0: none it can correct)
const std::array<uint32_t, 32>& headerFix()
{
    static const std::array<uint32_t, 32> t = [] {
        std::array<uint32_t, 32> a{};
        for (int p = 0; p < kHeaderBits; ++p)
            a[size_t(headerSyndrome(1u << p))] = 1u << p;
        return a;
    }();
    return t;
}

uint32_t reverseBits(uint32_t v, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; ++i)
        r |= ((v >> i) & 1) << (n - 1 - i);
    return r;
}

void descramble(std::vector<uint8_t>& bits)
{
    uint32_t l = 0x6959;
    for (uint8_t& b : bits) {
        const uint32_t bit = ((l >> 0) ^ (l >> 14)) & 1;
        l = (l >> 1) | (bit << 14);
        b ^= uint8_t(bit);
    }
}

int fecOctets(int lastBlockLen)
{
    return lastBlockLen < 3 ? 0 : lastBlockLen < 31 ? 2 : lastBlockLen < 68 ? 4 : 6;
}

// Where the octets go in the Reed-Solomon blocks: column by column, a byte
// per block, the short last block left out once it is full.
std::vector<std::pair<int, int>> interleave(int len, int rows, int fillwidth, int offset)
{
    std::vector<std::pair<int, int>> pos;
    pos.reserve(size_t(len));
    int lastRowLen = len % fillwidth;
    if (lastRowLen == 0)
        lastRowLen = fillwidth;
    int row = 0, col = offset;
    for (int i = 0; i < len; ++i) {
        if (row == rows - 1 && col >= lastRowLen + offset) {
            row = 0;
            ++col;
        }
        pos.emplace_back(row++, col);
        if (row == rows) {
            row = 0;
            ++col;
        }
    }
    return pos;
}

uint16_t crc16(const uint8_t* d, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; ++i) {
        crc ^= d[i];
        for (int k = 0; k < 8; ++k)
            crc = uint16_t((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
    }
    return crc;
}

Vdl2Address parseAddress(const uint8_t* b)
{
    const uint32_t v = uint32_t(b[0] >> 1) | (uint32_t(b[1] & 0xfe) << 6) | (uint32_t(b[2] & 0xfe) << 13) | (uint32_t(b[3] & 0xfe) << 20);
    const uint32_t a = reverseBits(v, 28);
    Vdl2Address r;
    r.addr = a & 0xFFFFFF;
    r.type = int((a >> 24) & 7);
    r.status = (a >> 27) & 1;
    return r;
}

QString clean(const QByteArray& b)
{
    QString s;
    for (char c : b)
        s += (uint8_t(c) >= 0x20 && uint8_t(c) < 0x7f) ? QLatin1Char(c) : (c == '\n' || c == '\r') ? QLatin1Char(' ') : QLatin1Char('.');
    return s.simplified();
}

} // namespace

QString Vdl2Frame::kind() const
{
    if (acars)
        return QStringLiteral("ACARS");
    if (!(control & 1))
        return QStringLiteral("I-frame");
    return (control & 3) == 1 ? QStringLiteral("S-frame") : QStringLiteral("U-frame");
}

std::optional<AcarsMessage> parseVdl2Acars(const QByteArray& info)
{
    if (info.size() < 3 + 12 || uint8_t(info[0]) != 0xFF || uint8_t(info[1]) != 0xFF || uint8_t(info[2]) != 0x01)
        return std::nullopt;
    QByteArray t = info.mid(3);
    for (char& c : t)
        c = char(c & 0x7F);   // the parity bit
    // the text ends at ETX or ETB (the block check and DEL follow)
    int end = int(t.size());
    for (int i = int(t.size()) - 1; i >= std::max(12, int(t.size()) - 4); --i)
        if (t[i] == '\x03' || t[i] == '\x17') {
            end = i;
            break;
        }
    t.truncate(end);
    AcarsMessage m;
    m.mode = t[0];
    m.registration = clean(t.mid(1, 7));
    while (m.registration.startsWith(QLatin1Char('.')))
        m.registration.remove(0, 1);
    m.label = clean(t.mid(9, 2));
    m.blockId = t[11];
    QByteArray body = t.mid(12);
    m.downlink = m.blockId >= '0' && m.blockId <= '9';
    if (body.startsWith('\x02')) {
        body.remove(0, 1);
        if (m.downlink && body.size() >= 10) {
            m.msgNo = clean(body.left(4));
            m.flight = clean(body.mid(4, 6));
            body.remove(0, 10);
        }
    }
    m.text = clean(body);
    return m;
}

std::optional<Vdl2Frame> parseVdl2Frame(const QByteArray& f)
{
    if (f.size() < 11)
        return std::nullopt;
    const auto* b = reinterpret_cast<const uint8_t*>(f.constData());
    if (crc16(b, size_t(f.size())) != 0xF0B8)
        return std::nullopt;
    Vdl2Frame fr;
    fr.dst = parseAddress(b);
    fr.src = parseAddress(b + 4);
    fr.control = b[8];
    fr.info = f.mid(9, f.size() - 11);
    if (!(fr.control & 1))
        fr.acars = parseVdl2Acars(fr.info);
    return fr;
}

Vdl2Demod::Vdl2Demod() : m_rs(0x187, 120, 1, 6, 0) {}

void Vdl2Demod::reset()
{
    m_buf.clear();
    m_ph.clear();
    m_scan = 0;
}

// Most places are not a training sequence: the first few steps already say so.
bool Vdl2Demod::quickReject(size_t at) const
{
    double d[4], s = 0, c = 0;
    for (int k = 1; k <= 4; ++k) {
        d[k - 1] = wrapPi(double(m_ph[at + size_t(k) * kVdl2Sps]) - m_ph[at + size_t(k - 1) * kVdl2Sps] - (kPreamble[k] - kPreamble[k - 1]) * M_PI / 4);
        s += std::sin(d[k - 1]);
        c += std::cos(d[k - 1]);
    }
    // four steps that agree (the same frequency error in each) give |sum| near 4
    return s * s + c * c < 3.0 * 3.0;
}

double Vdl2Demod::syncError(size_t at, double* freq) const
{
    double d[kPreambleSymbols - 1];
    double s = 0, c = 0;
    double prev = m_ph[at];
    for (int k = 1; k < kPreambleSymbols; ++k) {
        const double ph = m_ph[at + size_t(k) * kVdl2Sps];
        d[k - 1] = wrapPi(ph - prev - (kPreamble[k] - kPreamble[k - 1]) * M_PI / 4);
        prev = ph;
        s += std::sin(d[k - 1]);
        c += std::cos(d[k - 1]);
    }
    *freq = std::atan2(s, c);   // radians a symbol
    double e = 0;
    for (double v : d)
        e += wrapPi(v - *freq) * wrapPi(v - *freq);
    return e / (kPreambleSymbols - 1);
}

std::vector<uint8_t> Vdl2Demod::bitsFrom(size_t at, double freq, int symbols) const
{
    std::vector<uint8_t> bits;
    bits.reserve(size_t(symbols) * 3);
    double prev = m_ph[at + size_t(kPreambleSymbols - 1) * kVdl2Sps];
    for (int k = kPreambleSymbols; k < kPreambleSymbols + symbols; ++k) {
        const double ph = m_ph[at + size_t(k) * kVdl2Sps];
        double d = ph - prev - freq;
        prev = ph;
        d = std::fmod(d, 2 * M_PI);
        if (d < 0)
            d += 2 * M_PI;
        const int v = kGray[int(std::lround(d / (M_PI / 4))) & 7];
        bits.push_back(uint8_t((v >> 2) & 1));
        bits.push_back(uint8_t((v >> 1) & 1));
        bits.push_back(uint8_t(v & 1));
    }
    return bits;
}

bool Vdl2Demod::decodeBurst(size_t at, double freq, size_t* used)
{
    *used = 0;
    std::vector<uint8_t> hb = bitsFrom(at, freq, kHeaderSymbols);
    descramble(hb);
    uint32_t r = 0;
    for (int i = 0; i < kHeaderBits; ++i)
        r = (r << 1) | hb[size_t(i)];
    bool corrected = false;
    if (const int s = headerSyndrome(r)) {
        const uint32_t fix = headerFix()[size_t(s)];
        if (!fix)
            return false;
        r ^= fix;
        corrected = true;
    }
    if ((r >> 22) & 7)
        return false;   // the reserved bits
    const int len = int(reverseBits((r >> 5) & 0x1FFFF, 17));
    if (len < 8 * 11 || len > (corrected ? 0x1FFF : 0x3FFF))
        return false;
    const int octets = (len + 7) / 8;
    int rows = octets / kRsK;
    int fec = rows * 6;
    const int lastLen = octets % kRsK;
    if (lastLen) {
        ++rows;
        fec += fecOctets(lastLen);
    }
    const int bitsNeeded = kHeaderBits + 8 * (octets + fec);
    const int symbols = (bitsNeeded + 2) / 3;
    const size_t end = at + size_t(kPreambleSymbols + symbols) * kVdl2Sps;
    if (end >= m_buf.size()) {
        *used = end;   // not all here yet
        return false;
    }
    std::vector<uint8_t> bits = bitsFrom(at, freq, symbols);
    descramble(bits);
    auto octet = [&bits](int i) {
        uint8_t v = 0;
        for (int k = 0; k < 8; ++k)
            v |= uint8_t(bits[size_t(kHeaderBits + 8 * i + k)] << k);   // first bit lowest
        return v;
    };
    std::vector<std::array<uint8_t, 255>> tab;
    tab.resize(size_t(rows));
    for (auto& t : tab)
        t.fill(0);
    const auto dpos = interleave(octets, rows, kRsK, 0);
    for (int i = 0; i < octets; ++i)
        tab[size_t(dpos[size_t(i)].first)][size_t(dpos[size_t(i)].second)] = octet(i);
    if (fec > 0) {
        const auto fpos = interleave(fec, rows, 6, kRsK);
        for (int j = 0; j < fec; ++j)
            tab[size_t(fpos[size_t(j)].first)][size_t(fpos[size_t(j)].second)] = octet(octets + j);
    }
    for (int b = 0; b < rows; ++b) {
        const bool last = b == rows - 1 && lastLen;
        const int f = last ? fecOctets(lastLen) : 6;
        if (f == 0)
            continue;
        std::vector<int> eras;
        for (int k = f; k < 6; ++k)
            eras.push_back(kRsK + k);   // not sent
        m_rs.decode(tab[size_t(b)].data(), eras);   // if it cannot, the CRC decides
    }
    std::vector<uint8_t> data(size_t(octets), uint8_t(0));
    for (int i = 0; i < octets; ++i)
        data[size_t(i)] = tab[size_t(dpos[size_t(i)].first)][size_t(dpos[size_t(i)].second)];
    *used = end;
    ++m_bursts;

    // HDLC: flags, bit stuffing, first bit lowest
    std::vector<uint8_t> fb;
    int ones = 0;
    bool in = false;
    for (int k = 0; k < len; ++k) {
        const int bit = (data[size_t(k / 8)] >> (k % 8)) & 1;
        if (bit) {
            ++ones;
            if (ones > 6) {
                in = false;   // abort
                fb.clear();
            } else if (ones <= 5 && in) {
                fb.push_back(1);
            }
            continue;
        }
        if (ones == 6) {   // a flag: what came before it is a frame
            if (in && fb.size() >= 6) {
                fb.resize(fb.size() - 6);   // the flag's 0 and five 1s
                if (fb.size() >= 8 * 11 && fb.size() % 8 == 0) {
                    QByteArray f(int(fb.size() / 8), '\0');
                    for (size_t i = 0; i < fb.size(); ++i)
                        f[int(i / 8)] = char(uint8_t(f[int(i / 8)]) | (fb[i] << (i % 8)));
                    if (auto fr = parseVdl2Frame(f)) {
                        if (m_frame)
                            m_frame(*fr);
                    } else {
                        ++m_badCrc;
                    }
                }
            }
            fb.clear();
            in = true;
        } else if (ones == 5) {
            // a stuffed 0: dropped
        } else if (in) {
            fb.push_back(0);
        }
        ones = 0;
    }
    return true;
}

void Vdl2Demod::process(const dsp::cf* x, size_t n)
{
    m_buf.insert(m_buf.end(), x, x + n);
    m_ph.reserve(m_buf.size());
    for (size_t i = 0; i < n; ++i)
        m_ph.push_back(std::atan2(x[i].imag(), x[i].real()));
    const size_t look = size_t(kPreambleSymbols + kHeaderSymbols + 1) * kVdl2Sps;
    while (m_scan + look < m_buf.size()) {
        double freq = 0;
        if (quickReject(m_scan) || syncError(m_scan, &freq) >= kSyncThreshold) {
            ++m_scan;
            continue;
        }
        // the best timing near here
        size_t best = m_scan;
        double bestErr = syncError(m_scan, &freq), bestFreq = freq;
        for (size_t k = 1; k < kVdl2Sps && m_scan + k + look < m_buf.size(); ++k) {
            double f = 0;
            const double e = syncError(m_scan + k, &f);
            if (e < bestErr)
                best = m_scan + k, bestErr = e, bestFreq = f;
        }
        size_t used = 0;
        if (decodeBurst(best, bestFreq, &used)) {
            m_scan = used;
        } else if (used) {
            break;   // wait for the rest of the burst
        } else {
            m_scan = best + 1;
        }
    }
    const size_t keep = 2 * look;
    if (m_scan > keep + 200000) {
        const size_t drop = m_scan - keep;
        m_buf.erase(m_buf.begin(), m_buf.begin() + std::ptrdiff_t(drop));
        m_ph.erase(m_ph.begin(), m_ph.begin() + std::ptrdiff_t(drop));
        m_scan -= drop;
    }
}

// ------------------------------------------------------------ for the tests

QByteArray vdl2TestAddress(uint32_t addr, int type, bool status, bool last)
{
    const uint32_t v = reverseBits((addr & 0xFFFFFF) | (uint32_t(type & 7) << 24) | (uint32_t(status) << 27), 28);
    QByteArray b(4, '\0');
    for (int i = 0; i < 4; ++i)
        b[i] = char(((v >> (7 * i)) & 0x7f) << 1);
    if (last)
        b[3] = char(b[3] | 1);
    return b;
}

QByteArray vdl2TestAcars(const QString& reg, const QString& label, char blockId, const QString& msgNo,
                         const QString& flight, const QString& text)
{
    QByteArray t;
    t += '2';   // mode
    t += reg.rightJustified(7, QLatin1Char('.')).toLatin1();
    t += '\x15';   // NAK
    t += label.toLatin1().left(2);
    t += blockId;
    t += '\x02';
    if (blockId >= '0' && blockId <= '9')
        t += msgNo.toLatin1().left(4) + flight.leftJustified(6, QLatin1Char(' ')).toLatin1().left(6);
    t += text.toLatin1();
    t += '\x03';
    for (char& c : t) {   // odd parity
        int ones = 0;
        for (int k = 0; k < 7; ++k)
            ones += (c >> k) & 1;
        if (!(ones & 1))
            c = char(c | 0x80);
    }
    t += QByteArray("\x12\x34\x7f", 3);   // the block check (not checked) and DEL
    return QByteArray("\xff\xff\x01", 3) + t;
}

std::vector<int> vdl2TestSymbols(const QList<QByteArray>& frames)
{
    // HDLC
    std::vector<uint8_t> h;
    auto flag = [&h] {
        for (int b : {0, 1, 1, 1, 1, 1, 1, 0})
            h.push_back(uint8_t(b));
    };
    flag();
    for (QByteArray f : frames) {
        const uint16_t fcs = uint16_t(~crc16(reinterpret_cast<const uint8_t*>(f.constData()), size_t(f.size())));
        f += char(fcs & 0xff);
        f += char(fcs >> 8);
        int ones = 0;
        for (char c : f)
            for (int k = 0; k < 8; ++k) {
                const int bit = (uint8_t(c) >> k) & 1;
                h.push_back(uint8_t(bit));
                ones = bit ? ones + 1 : 0;
                if (ones == 5) {
                    h.push_back(0);
                    ones = 0;
                }
            }
        flag();
    }
    const int len = int(h.size());
    const int octets = (len + 7) / 8;
    h.resize(size_t(octets) * 8, 0);
    std::vector<uint8_t> data(size_t(octets), uint8_t(0));
    for (int i = 0; i < len; ++i)
        data[size_t(i / 8)] |= uint8_t(h[size_t(i)] << (i % 8));

    // Reed-Solomon, interleaved
    int rows = octets / kRsK, fec = rows * 6;
    const int lastLen = octets % kRsK;
    if (lastLen) {
        ++rows;
        fec += fecOctets(lastLen);
    }
    std::vector<std::array<uint8_t, 255>> tab;
    tab.resize(size_t(rows));
    for (auto& t : tab)
        t.fill(0);
    const auto dpos = interleave(octets, rows, kRsK, 0);
    for (int i = 0; i < octets; ++i)
        tab[size_t(dpos[size_t(i)].first)][size_t(dpos[size_t(i)].second)] = data[size_t(i)];
    decode::ReedSolomon rs(0x187, 120, 1, 6, 0);
    for (auto& t : tab)
        rs.encode(t.data(), t.data() + kRsK);
    std::vector<uint8_t> fecBytes;
    if (fec > 0)
        for (const auto& [r, c] : interleave(fec, rows, 6, kRsK))
            fecBytes.push_back(tab[size_t(r)][size_t(c)]);

    // header: three reserved bits, the length (lowest bit first), five check bits
    uint32_t r = reverseBits(uint32_t(len), 17) << 5;
    r |= uint32_t(headerSyndrome(r));
    std::vector<uint8_t> bits;
    for (int i = kHeaderBits - 1; i >= 0; --i)
        bits.push_back(uint8_t((r >> i) & 1));
    for (uint8_t o : data)
        for (int k = 0; k < 8; ++k)
            bits.push_back(uint8_t((o >> k) & 1));
    for (uint8_t o : fecBytes)
        for (int k = 0; k < 8; ++k)
            bits.push_back(uint8_t((o >> k) & 1));
    descramble(bits);   // scrambling is the same
    while (bits.size() % 3)
        bits.push_back(0);

    std::vector<int> sym(kPreamble, kPreamble + kPreambleSymbols);
    int inv[8];
    for (int i = 0; i < 8; ++i)
        inv[kGray[i]] = i;
    int phase = kPreamble[kPreambleSymbols - 1];
    for (size_t i = 0; i < bits.size(); i += 3) {
        phase += inv[(bits[i] << 2) | (bits[i + 1] << 1) | bits[i + 2]];
        sym.push_back(phase);
    }
    return sym;
}

} // namespace sdrint::adsb
