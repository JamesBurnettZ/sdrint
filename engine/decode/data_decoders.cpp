// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/data_decoders.h"

#include <QRegularExpression>
#include <QtAlgorithms>
#include <algorithm>
#include <cmath>

namespace sdrint::decode {

namespace {

int ones(uint64_t v) { return int(qPopulationCount(quint64(v))); }

uint32_t reversed(uint32_t v)
{
    uint32_t r = 0;
    for (int i = 0; i < 32; ++i)
        r |= ((v >> i) & 1u) << (31 - i);
    return r;
}

uint32_t remainder31(uint32_t code31)   // x^10+x^9+x^8+x^6+x^5+x^3+1
{
    for (int i = 30; i >= 10; --i)
        if (code31 >> i & 1)
            code31 ^= 0x769u << (i - 10);
    return code31;
}

constexpr char kDigits[] = "0123456789*U -)(";

} // namespace

// ------------------------------------------------------------ BCH(31,21)

uint32_t bchEncode(uint32_t info21)
{
    uint32_t w = (info21 & 0x1FFFFF) << 10;
    w = (w | remainder31(w)) << 1;
    return w | uint32_t(ones(w) & 1);
}

int bchCorrect(uint32_t& word)
{
    // remainder -> the one or two flipped bits that cause it
    static const std::vector<uint32_t> table = [] {
        std::vector<uint32_t> t(1024, 0);
        for (int i = 0; i < 31; ++i) {
            t[remainder31(1u << i)] = 1u << i;
            for (int j = 0; j < i; ++j)
                t[remainder31(1u << i ^ 1u << j)] = 1u << i | 1u << j;
        }
        return t;
    }();
    const uint32_t s = remainder31(word >> 1);
    if (s && !table[s])
        return -1;
    const uint32_t fixed = word ^ (table[s] << 1);
    const int parity = ones(fixed) & 1, n = ones(table[s]) + parity;
    if (n > 2)
        return -1;
    word = fixed ^ uint32_t(parity);
    return n;
}

// ------------------------------------------------------------ FSK

void BasebandFsk::configure(double rate, double baud, std::function<void(int)> cb)
{
    m_cb = std::move(cb);
    m_step = baud / rate;
    m_clock = 0;
    m_prev = 0;
    m_ring.assign(size_t(std::max(1.0, std::round(rate / baud))), 0.f);
    m_rp = 0;
    m_sum = 0;
    m_hi = m_lo = 0;
    m_decay = float(baud / rate / 50);
}

void BasebandFsk::process(const float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        const float v = std::clamp(x[i], -1.5f, 1.5f);   // noise peaks
        m_sum += double(v - m_ring[m_rp]);
        m_ring[m_rp] = v;
        if (++m_rp == m_ring.size()) {
            m_rp = 0;
            m_sum = 0;   // rounding errors do not pile up
            for (float r : m_ring)
                m_sum += double(r);
        }
        const float y = float(m_sum / double(m_ring.size()));
        const float mid = (m_hi + m_lo) / 2;
        m_hi = std::max(y, m_hi + m_decay * (mid - m_hi));
        m_lo = std::min(y, m_lo + m_decay * (mid - m_lo));
        const float v0 = m_prev, v1 = y - (m_hi + m_lo) / 2;
        m_prev = v1;
        m_clock += m_step;
        if ((v0 > 0) != (v1 > 0)) {   // the levels changed between these two samples
            const double at = m_clock - m_step * double(v1 / (v1 - v0));
            m_clock -= 0.08 * (at - std::floor(at) - 0.5);
        }
        if (m_clock >= 1) {
            m_clock -= 1;
            const double late = std::clamp(m_clock / m_step, 0.0, 1.0);
            m_cb(double(v1) + late * double(v0 - v1) > 0);
        }
    }
}

// ------------------------------------------------------------ POCSAG

namespace {
constexpr uint32_t kPocsagSync = 0x7CD215D8, kPocsagIdle = 0x7A89C197;
}

void Pocsag::configure(double rate, int baud, Report r)
{
    m_report = std::move(r);
    m_name = QStringLiteral("POCSAG%1").arg(baud);
    m_fsk.configure(rate, baud, [this](int b) { bit(b); });
    m_reg = m_flip = 0;
    m_left = m_wait = 0;
    m_address = -1;
    m_bits.clear();
}

void Pocsag::bit(int high)
{
    m_reg = m_reg << 1 | uint32_t(high ^ 1);   // a 1 is the lower frequency
    if (m_left) {
        const int at = 512 - m_left--;
        if (at % 32 == 31)
            m_words[size_t(at / 32)] = m_reg ^ m_flip;
        if (!m_left)
            batch();
        return;
    }
    if (m_wait) {   // inside a transmission: a damaged sync word will do
        if (--m_wait <= 2 && ones((m_reg ^ m_flip) ^ kPocsagSync) <= 5) {
            m_wait = 0;
            m_left = 512;
        } else if (!m_wait) {
            finish();
        }
        return;
    }
    for (uint32_t flip : {0u, ~0u}) {
        if (ones((m_reg ^ flip) ^ kPocsagSync) <= 2) {
            m_flip = flip;
            m_left = 512;
        }
    }
}

void Pocsag::batch()
{
    std::array<int, 16> fixed{};
    int good = 0;
    for (size_t i = 0; i < 16; ++i)
        good += (fixed[i] = bchCorrect(m_words[i])) >= 0;
    if (good < 10) {   // noise passes for a correctable word one time in four
        finish();
        return;
    }
    for (size_t i = 0; i < 16; ++i) {
        const uint32_t w = m_words[i];
        if (fixed[i] < 0) {
            if (m_address >= 0)
                m_bits.insert(m_bits.end(), 20, int8_t(-1));
        } else if (w == kPocsagIdle) {
            finish();
        } else if (w >> 31) {
            for (int b = 30; b >= 11 && m_address >= 0; --b)
                m_bits.push_back(int8_t(w >> b & 1));
        } else {
            finish();
            m_address = qint64(w >> 13 & 0x3FFFF) << 3 | qint64(i / 2);
            m_function = int(w >> 11 & 3);
        }
    }
    m_wait = 34;
}

void Pocsag::finish()
{
    if (m_address < 0)
        return;
    while (!m_bits.empty() && m_bits.back() < 0)   // the transmission broke off
        m_bits.pop_back();
    auto symbol = [this](size_t at, int width) {   // lowest bit first; -1: lost
        int v = 0;
        for (int i = 0; i < width; ++i) {
            if (m_bits[at + size_t(i)] < 0)
                return -1;
            v |= m_bits[at + size_t(i)] << i;
        }
        return v;
    };
    QString num, alpha;
    int strange = 0, odd = 0;
    for (size_t at = 0; at + 4 <= m_bits.size(); at += 4) {
        const int v = symbol(at, 4);
        num += QLatin1Char(v < 0 ? '?' : kDigits[v]);
        odd += v == 10 || v == 11;
    }
    for (size_t at = 0; at + 7 <= m_bits.size(); at += 7) {
        const int v = symbol(at, 7);
        if (v == 3 || v == 4 || v == 0 || v == 23)   // end of text, filling
            continue;
        if (v == '\n' || v == '\r' || v == '\t')
            alpha += QLatin1Char(' ');
        else if (v >= 32 && v < 127)
            alpha += QLatin1Char(char(v));
        else
            alpha += QLatin1Char('?'), strange += v >= 0;
    }
    num = num.trimmed();
    alpha = alpha.simplified();
    QString text = QStringLiteral("Address: %1  Function: %2").arg(m_address).arg(m_function);
    // Function 0 is for digits by convention only
    const bool digits = m_function == 0 ? !(odd && !strange && alpha.size() >= 3) : strange * 6 > alpha.size();
    if (!m_bits.empty() && !(digits ? num : alpha).isEmpty())
        text += digits ? QStringLiteral("  Numeric: ") + num : QStringLiteral("  Alpha: ") + alpha;
    m_address = -1;
    m_bits.clear();
    m_report(m_name, text);
}

// ------------------------------------------------------------ FLEX

namespace {
struct FlexMode { uint16_t code; int baud, levels; };
constexpr FlexMode kFlexModes[] = {{0x870C, 1600, 2}, {0xB068, 1600, 4}, {0x7B18, 3200, 2}, {0xDEA0, 3200, 4}, {0x4C7C, 3200, 4}};
constexpr uint32_t kFlexMarker = 0xA6C6AAAA;
} // namespace

bool Flex::checksum(uint32_t w)
{
    uint32_t s = w >> 20 & 1;
    for (int i = 0; i < 20; i += 4)
        s += w >> i & 15;
    return (s & 15) == 15;
}

void Flex::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_rate = rate;
    m_fsk.configure(rate, 1600, [this](int b) { syncBit(b); });
    m_regHi = m_regLo = 0;
    m_hist.assign(size_t(rate / 1600 * 96), 0.f);
    m_n = 0;
    m_locked = false;
    m_parts.clear();
}

void Flex::process(const float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        m_hist[size_t(m_n % m_hist.size())] = std::clamp(x[i], -1.5f, 1.5f);
        ++m_n;
        if (!m_locked) {
            m_fsk.process(x + i, 1);
            continue;
        }
        if (double(m_n) < m_next + 1)
            continue;
        // the mean of the middle of the symbol
        const double begin = m_next - 0.85 * m_sps, end = m_next - 0.15 * m_sps;
        float s = 0;
        int k = 0;
        for (quint64 at = quint64(std::ceil(begin)); double(at) < end; ++at, ++k)
            s += m_hist[size_t(at % m_hist.size())];
        symbol((s / float(std::max(k, 1)) - m_center) * m_gain);
    }
}

// The start of a frame: code, marker, ~code and ~marker, always at 1600 baud.
void Flex::syncBit(int high)
{
    m_regHi = m_regHi << 1 | m_regLo >> 63;
    m_regLo = m_regLo << 1 | uint64_t(high ^ 1);
    for (bool flip : {false, true}) {
        const uint64_t f = flip ? ~0ULL : 0, lo = m_regLo ^ f, hi = m_regHi ^ f;
        const uint32_t marker = uint32_t(lo >> 32);
        if (ones(marker ^ kFlexMarker) + ones((lo & 0xFFFF) ^ 0x5939) > 4)
            continue;
        const uint16_t a = uint16_t(hi), b = uint16_t(~(lo >> 16));
        for (int m = 0; m < int(std::size(kFlexModes)); ++m) {
            if (ones(uint16_t(a ^ kFlexModes[m].code)) + ones(uint16_t(b ^ kFlexModes[m].code)) <= 5) {
                lock(m, flip);
                return;
            }
        }
    }
}

// The known 80 bits tell the exact timing, the center and the deviation.
void Flex::lock(int mode, bool flip)
{
    const uint16_t code = kFlexModes[mode].code;
    std::array<float, 80> want{};
    const uint64_t lo = uint64_t(kFlexMarker) << 32 | uint64_t(uint16_t(~code)) << 16 | 0x5939;
    for (int i = 0; i < 80; ++i) {
        const int b = i < 16 ? code >> (15 - i) & 1 : int(lo >> (79 - i) & 1);
        want[size_t(i)] = (b != 0) != flip ? -1.f : 1.f;
    }
    const double sps = m_rate / 1600;
    double best = -1, bestEnd = double(m_n);
    float center = 0, gain = 1;
    for (int shift = 0; shift <= int(sps * 1.2); ++shift) {
        const double end = double(m_n) - shift;
        double sv = 0, sw = 0, svw = 0;
        for (int i = 0; i < 80; ++i) {
            const double from = end - (80 - i) * sps;
            double s = 0;
            int k = 0;
            for (quint64 at = quint64(std::ceil(from)); double(at) < from + sps; ++at, ++k)
                s += double(m_hist[size_t(at % m_hist.size())]);
            s /= k;
            sv += s;
            sw += double(want[size_t(i)]);
            svw += s * double(want[size_t(i)]);
        }
        const double amp = (svw - sv * sw / 80) / (80 - sw * sw / 80);
        if (amp > best) {
            best = amp;
            bestEnd = end;
            center = float((sv - amp * sw) / 80);
            gain = float(1 / amp);
        }
    }
    if (best < 0.2)
        return;
    m_locked = true;
    m_mode = mode;
    m_center = center;
    m_gain = flip ? -gain : gain;
    m_sps = sps;
    m_next = bestEnd + sps;
    m_prevSym = -1;
    m_count = 0;
    m_fiw = 0;
    for (auto& w : m_words)
        w.fill(0);
}

void Flex::symbol(float v)
{
    const FlexMode& mode = kFlexModes[m_mode];
    const int second = mode.baud / 40, data = mode.baud * 176 / 100;
    const int at = m_count++;
    const bool early = at < 32;   // the frame word is sent like the sync words

    // Timing: the level where two symbols meet is halfway between them
    const bool four = mode.levels == 4 && at >= 32 + second;
    const float level = four ? (v > 2 / 3.f ? 1.f : v > 0 ? 1 / 3.f : v > -2 / 3.f ? -1 / 3.f : -1.f) : (v > 0 ? 1.f : -1.f);
    if (std::abs(level - m_prevSym) > 1.5f) {
        const double edge = m_next - m_sps;
        const float e = (m_hist[size_t(quint64(edge) % m_hist.size())] - m_center) * m_gain - (level + m_prevSym) / 2;
        m_next -= std::clamp(double(level > m_prevSym ? e : -e), -1.0, 1.0) * m_sps * 0.02;
    }
    m_prevSym = level;

    if (early) {
        m_fiw = m_fiw >> 1 | (v > 0 ? 0x80000000u : 0u);
        if (at == 31) {
            uint32_t w = reversed(m_fiw);
            const bool ok = bchCorrect(w) >= 0;
            const uint32_t info = reversed(w) & 0x1FFFFF;
            if (!ok || !checksum(info)) {
                m_locked = false;
                return;
            }
            m_cycle = int(info >> 4 & 15);
            m_frame = int(info >> 8 & 127);
            m_sps = m_rate / mode.baud;
        }
    } else if (at >= 32 + second) {
        const int n = at - 32 - second, half = mode.baud / 1600;
        const int i = n / half;              // bit of the phase
        const size_t p = size_t(n % half) * 2;   // A/B, then C/D
        const size_t word = size_t(i / 256 * 8 + i % 8);
        auto put = [&](size_t ph, bool b) { m_words[ph][word] = m_words[ph][word] >> 1 | (b ? 0x80000000u : 0u); };
        put(p, level > 0);
        if (mode.levels == 4)
            put(p + 1, std::abs(level) < 0.5f);
        if (n + 1 == data) {
            m_locked = false;
            m_regHi = m_regLo = 0;
            frame();
            return;
        }
    }
    m_next += m_sps;
}

void Flex::frame()
{
    const FlexMode& mode = kFlexModes[m_mode];
    for (int p = 0; p < 4; ++p)
        if ((mode.baud == 3200 || p < 2) && (mode.levels == 4 || p % 2 == 0))
            phase(p);
    for (auto it = m_parts.begin(); it != m_parts.end();)
        it = ++it->at > 64 ? m_parts.erase(it) : std::next(it);   // the rest never came
}

void Flex::page(int p, quint64 capcode, const QString& kind, const QString& text)
{
    const FlexMode& mode = kFlexModes[m_mode];
    m_report(QStringLiteral("FLEX"), QStringLiteral("%1/%2/%3|%4.%5|%6|%7%8")
                 .arg(mode.baud).arg(mode.levels).arg(QLatin1Char(char('A' + p)))
                 .arg(m_cycle, 2, 10, QLatin1Char('0')).arg(m_frame, 3, 10, QLatin1Char('0'))
                 .arg(capcode, 10, 10, QLatin1Char('0')).arg(kind, text.isEmpty() ? QString() : QLatin1Char('|') + text));
}

void Flex::phase(int p)
{
    std::array<int64_t, 88> w{};   // -1: lost
    for (size_t i = 0; i < 88; ++i) {
        uint32_t c = reversed(m_words[size_t(p)][i]);
        w[i] = bchCorrect(c) >= 0 ? int64_t(reversed(c) & 0x1FFFFF) : -1;
    }
    const auto at = [&w](int i) { return i >= 0 && i < 88 ? w[size_t(i)] : int64_t(-1); };
    if (w[0] <= 0 || w[0] == 0x1FFFFF || !checksum(uint32_t(w[0])))
        return;
    const int vectors = int(w[0] >> 10 & 63), addresses = int(w[0] >> 8 & 3) + 1;
    for (int i = addresses; i < vectors; ++i) {
        const int64_t a = at(i);
        const int v = vectors + i - addresses;
        if (a <= 0 || a == 0x1FFFFF)
            continue;
        quint64 cap = 0;
        const bool isLong = a < 0x8001 || (a > 0x1E0000 && a < 0x1F0001) || a > 0x1F7FFE;
        if (isLong) {
            const int64_t b = at(++i);
            if (b < 0)
                continue;
            cap = quint64(a) + (quint64(b ^ 0x1FFFFF) << 15) + 0x1F9000;
        } else if (a <= 0x1E0000) {
            cap = quint64(a) - 0x8000;
        } else {
            continue;   // information and network addresses
        }
        const int64_t vec = at(v);
        if (vec < 0 || !checksum(uint32_t(vec)))
            continue;
        const int type = int(vec >> 4 & 7), first = int(vec >> 7 & 127);
        if (type == 5) {   // text
            const int len = int(vec >> 14 & 127), head = isLong ? v + 1 : first;
            const int from = isLong ? first : first + 1, to = first + len - (isLong ? 1 : 0);
            const int64_t h = at(head);
            if (h < 0 || len < 1)
                continue;
            const bool more = h >> 10 & 1;
            const int part = int(h >> 11 & 3), number = int(h >> 13 & 63);
            QString s;
            for (int k = from; k < to; ++k) {
                const int64_t d = at(k);
                for (int c = k == from && part == 3 ? 1 : 0; c < 3; ++c) {   // a signature comes first
                    const int ch = int(d >> (7 * c) & 127);
                    if (d < 0)
                        s += QLatin1Char('?');
                    else if (ch == '\n' || ch == '\r' || ch == '\t')
                        s += QLatin1Char(' ');
                    else if (ch >= 32 && ch < 127)
                        s += QLatin1Char(char(ch));
                }
            }
            const quint64 key = cap << 6 | quint64(number);
            if (part != 3)
                s = (m_parts.contains(key) ? m_parts.value(key).text : QStringLiteral("... ")) + s;
            if (more) {
                m_parts.insert(key, Part{s, 0});
                continue;
            }
            m_parts.remove(key);
            page(p, cap, QStringLiteral("ALN"), s.trimmed());
        } else if (type == 3 || type == 4 || type == 7) {   // digits
            std::vector<int8_t> bits;
            const int words = int(vec >> 14 & 7) + 1;
            for (int k = 0; k < words; ++k) {
                const int64_t d = at(isLong ? (k ? first + k - 1 : v + 1) : first + k);
                for (int b = 0; b < 21; ++b)
                    bits.push_back(int8_t(d < 0 ? -1 : d >> b & 1));
            }
            QString s;
            for (size_t b = type == 7 ? 10 : 2; b + 4 <= bits.size(); b += 4) {
                const bool lost = std::any_of(bits.begin() + qsizetype(b), bits.begin() + qsizetype(b) + 4, [](int8_t x) { return x < 0; });
                const int d = lost ? 0 : bits[b] | bits[b + 1] << 1 | bits[b + 2] << 2 | bits[b + 3] << 3;
                s += QLatin1Char(lost ? '?' : d == 10 ? ' ' : kDigits[d]);
            }
            page(p, cap, QStringLiteral("NUM"), s.trimmed());
        } else if (type == 2) {
            page(p, cap, QStringLiteral("TON"), {});
        }
    }
}

// ------------------------------------------------------------ EAS

void Eas::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_rate = rate;
    // mark 2083.3 Hz, space 1562.5 Hz, 520.83 bit/s
    m_fsk.configure(rate, 1822.917, 260.417, 520.8333, [this](int b) { bit(b); });
    m_reg = 0;
    m_nbits = -1;
    m_buf.clear();
    m_copies.clear();
    m_n = m_copyAt = m_endAt = 0;
    m_told = false;
}

void Eas::process(const float* x, size_t n)
{
    m_fsk.process(x, n);
    m_n += n;
    if (!m_copies.isEmpty() && m_nbits < 0 && double(m_n - m_copyAt) > 3 * m_rate)
        flush();
}

void Eas::bit(int b)
{
    m_reg = m_reg >> 1 | uint64_t(b) << 63;   // lowest bit first
    if (m_nbits < 0) {
        const uint32_t last = uint32_t(m_reg >> 32);
        if (ones(last ^ 0x435A435Au) <= 1) {   // "ZCZC"
            m_nbits = 0;
            m_buf = "ZCZC";
        } else if (last == 0x4E4E4E4Eu && (m_reg & 0xFFFFFFFFu) == 0xABABABABu) {   // "NNNN" after the preamble
            if (!m_endAt || double(m_n - m_endAt) > 10 * m_rate) {
                flush();
                m_report(QStringLiteral("EAS"), QStringLiteral("NNNN (end of the alert)"));
            }
            m_endAt = std::max<quint64>(m_n, 1);
        }
        return;
    }
    m_cur = uint8_t(m_cur >> 1 | b << 7);
    if (++m_nbits < 8)
        return;
    m_nbits = 0;
    const char c = char(m_cur & 0x7F);
    const qsizetype plus = m_buf.indexOf('+');
    m_buf.append(c);
    const bool done = plus > 0 && m_buf.indexOf('-', plus) > 0 && m_buf.mid(plus).count('-') == 3;
    if (done || m_buf.size() > 268 || m_cur == 0xAB || m_cur == 0 || m_cur == 0xFF) {
        m_nbits = -1;
        if (done)
            copy();
    }
}

void Eas::copy()
{
    if (!m_copies.isEmpty() && double(m_n - m_copyAt) > 10 * m_rate)
        flush();
    m_copies.append(m_buf);
    m_copyAt = m_n;
    if (m_copies.size() >= 3)
        flush();
}

// Two copies out of three outvote an error in the other.
void Eas::flush()
{
    const QList<QByteArray> all = std::exchange(m_copies, {});
    if (all.isEmpty())
        return;
    QByteArray s = all.first();
    for (const QByteArray& c : all)
        if (all.count(c) > all.count(s))
            s = c;
    if (all.size() == 3 && all.count(s) == 1 && all[0].size() == all[1].size() && all[1].size() == all[2].size())
        for (qsizetype i = 0; i < s.size(); ++i)
            s[i] = char((all[0][i] & all[1][i]) | (all[1][i] & all[2][i]) | (all[0][i] & all[2][i]));
    static const QRegularExpression valid(QStringLiteral("^ZCZC-[A-Z]{3}-[A-Z0-9]{3}(-\\d{6}){1,31}\\+\\d{4}-\\d{7}-[ -~]{1,8}-$"));
    const QString t = QString::fromLatin1(s);
    if (valid.match(t).hasMatch())
        m_report(QStringLiteral("EAS"), t);
}

// ------------------------------------------------------------ DTMF

void Dtmf::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_rate = rate;
    m_a = float(1 / (1 + 2 * M_PI * 400 / rate));
    m_x1 = m_y1 = m_x2 = m_y2 = 0;
    m_len = size_t(rate * 0.025);
    m_win.clear();
    m_last = 0;
    m_run = m_gap = 0;
    m_taken = false;
    m_digits.clear();
}

void Dtmf::process(const float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        // squelch tones and a frequency error are not part of it
        m_y1 = m_a * (m_y1 + x[i] - m_x1);
        m_x1 = x[i];
        m_y2 = m_a * (m_y2 + m_y1 - m_x2);
        m_x2 = m_y1;
        m_win.push_back(m_y2);
        if (m_win.size() == m_len) {
            window();
            m_win.erase(m_win.begin(), m_win.begin() + qsizetype(m_len / 2));
        }
    }
}

void Dtmf::window()
{
    static constexpr double rows[] = {697, 770, 852, 941}, cols[] = {1209, 1336, 1477, 1633};
    static constexpr char keys[] = "123A456B789C*0#D";
    auto power = [this](double f) {   // share of the window's energy in a tone
        double re = 0, im = 0;
        for (size_t i = 0; i < m_len; ++i) {
            const double w = 2 * M_PI * f * double(i) / m_rate;
            re += double(m_win[i]) * std::cos(w);
            im += double(m_win[i]) * std::sin(w);
        }
        return 2 * (re * re + im * im) / double(m_len);
    };
    double total = 1e-9;
    for (float v : m_win)
        total += double(v) * double(v);
    auto strongest = [&](const double (&f)[4], double& p) {
        double all[4];
        int best = 0;
        for (int i = 0; i < 4; ++i)
            if ((all[i] = power(f[i])) > all[best])
                best = i;
        p = all[best];
        for (int i = 0; i < 4; ++i)
            if (i != best && all[i] * 5 > p)
                return -1;
        return best;
    };
    double pr = 0, pc = 0;
    const int r = strongest(rows, pr), c = strongest(cols, pc);
    char key = 0;
    if (r >= 0 && c >= 0 && pr + pc > 0.75 * total && pr < 8 * pc && pc < 8 * pr)
        key = keys[r * 4 + c];
    if (!key) {
        m_run = 0;
        if (++m_gap >= 2) {   // one bad window does not split a digit
            m_last = 0;
            m_taken = false;
        }
    } else {
        if (key != m_last) {
            m_last = key;
            m_run = 0;
            m_taken = false;
        }
        m_gap = 0;
        if (++m_run >= 2 && !m_taken) {
            m_digits += QLatin1Char(key);
            m_taken = true;
        }
    }
    if (!m_digits.isEmpty() && (m_gap > 80 || m_digits.size() >= 40)) {   // a second of silence
        m_report(QStringLiteral("DTMF"), m_digits);
        m_digits.clear();
    }
}

// ------------------------------------------------------------ FMS

int Fms::crc(uint64_t v)
{
    int r = 0;   // x^7 + x^6 + x^2 + 1
    for (int i = 39; i >= 0; --i) {
        const int top = (r >> 6 & 1) ^ int(v >> i & 1);
        r = (r << 1 & 0x7F) ^ (top ? 0x45 : 0);
    }
    return r;
}

void Fms::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_fsk.configure(rate, 1500, 300, 1200, [this](int b) { bit(b); });
    m_reg = 0;
    m_left = 0;
}

void Fms::bit(int high)
{
    m_reg = m_reg << 1 | uint64_t(high ^ 1);   // a 1 is 1200 Hz
    if (!m_left) {
        if ((m_reg & 0x3FFFF) == (0x3FFu << 8 | 0x1A))   // ones, then the sync word
            m_left = 48;
        return;
    }
    if (--m_left)
        return;
    const uint64_t all = m_reg & 0xFFFFFFFFFFFFULL, v = all >> 8;
    if (crc(v) != int(all >> 1 & 0x7F) || !v)
        return;
    auto digit = [v](int i) {   // lowest bit first
        const int n = int(v >> (36 - 4 * i) & 15);
        return (n & 1) << 3 | (n & 2) << 1 | (n & 4) >> 1 | (n & 8) >> 3;
    };
    auto hex = [&](int from, int n) {
        QString s;
        for (int i = from; i < from + n; ++i)
            s += QString::number(digit(i), 16).toUpper();
        return s;
    };
    const bool toBase = !(v >> 2 & 1);   // direction
    m_report(QStringLiteral("FMSFSK"), QStringLiteral("service %1 · state %2 · place %3 · vehicle %4 · status %5 · %6")
                 .arg(hex(0, 1), hex(1, 1), hex(2, 2), hex(4, 4), hex(8, 1), toBase ? QStringLiteral("to control room") : QStringLiteral("to vehicle")));
}

// ------------------------------------------------------------ 9600 baud packet radio

void Packet9600::configure(double rate, std::function<void(const QByteArray&)> frame)
{
    m_reg = 0;
    m_hdlc.reset();
    m_hdlc.setCallback(std::move(frame));
    m_fsk.configure(rate, 9600, [this](int b) {
        m_hdlc.pushLineBit(b ^ int(m_reg >> 11 & 1) ^ int(m_reg >> 16 & 1));   // 1 + x^12 + x^17
        m_reg = m_reg << 1 | uint32_t(b);
    });
}

} // namespace sdrint::decode
