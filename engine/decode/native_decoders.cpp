// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/native_decoders.h"

#include <QStringList>
#include <algorithm>
#include <cmath>
#include <complex>

namespace sdrint::decode {

namespace {

// printable text from off-air bytes
QString clean(const QByteArray& b)
{
    QString s;
    for (char c : b) {
        const uint8_t u = uint8_t(c) & 0x7F;
        if (u == '\n' || u == '\r')
            s += QLatin1Char(' ');
        else if (u >= 32 && u < 127)
            s += QLatin1Char(char(u));
    }
    return s.simplified();
}

double goertzel(const float* x, size_t n, double f, double rate)
{
    const double c = 2 * std::cos(2 * M_PI * f / rate);
    double a = 0, b = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = double(x[i]) + c * a - b;
        b = a;
        a = t;
    }
    return a * a + b * b - c * a * b;
}

} // namespace

// ------------------------------------------------------------ building blocks

void Resampler::configure(double inRate, double outRate, double cutoffHz)
{
    m_taps = std::clamp(int(std::ceil(4.0 * inRate / cutoffHz)), 16, 256);
    m_h.assign(size_t((kPhases + 1) * m_taps), 0.f);
    const double fc = cutoffHz / inRate, half = m_taps / 2.0;
    for (int p = 0; p <= kPhases; ++p) {
        double sum = 0;
        for (int k = 0; k < m_taps; ++k) {
            const double t = k - half + double(p) / kPhases;   // newest sample last
            const double s = std::fabs(t) < 1e-9 ? 2 * fc : std::sin(2 * M_PI * fc * t) / (M_PI * t);
            const double w = std::fabs(t) >= half ? 0 : 0.42 + 0.5 * std::cos(M_PI * t / half) + 0.08 * std::cos(2 * M_PI * t / half);
            m_h[size_t(p * m_taps + k)] = float(s * w);
            sum += s * w;
        }
        for (int k = 0; k < m_taps; ++k)
            m_h[size_t(p * m_taps + k)] /= float(sum);
    }
    m_hist.assign(size_t(2 * m_taps), 0.f);
    m_pos = 0;
    m_step = inRate / outRate;
    m_t = 0;
}

void Resampler::process(const float* in, size_t n, std::vector<float>& out)
{
    for (size_t i = 0; i < n; ++i) {
        m_hist[size_t(m_pos)] = m_hist[size_t(m_pos + m_taps)] = in[i];
        if (++m_pos == m_taps)
            m_pos = 0;
        const float* h = m_hist.data() + m_pos;   // oldest first
        // outputs that fall within [0, 1) sample after this one
        for (; m_t < 1; m_t += m_step) {
            const double p = (1 - m_t) * kPhases;
            const int i0 = std::min(int(p), kPhases - 1);
            const float f = float(p - i0);
            const float* a = m_h.data() + i0 * m_taps;
            const float* b = a + m_taps;
            float y = 0;
            for (int k = 0; k < m_taps; ++k)
                y += h[k] * (a[k] + f * (b[k] - a[k]));
            out.push_back(y);
        }
        m_t -= 1;
    }
}

void Slicer::configure(double rate, double baud, std::function<void(int)> cb, float offset)
{
    m_cb = std::move(cb);
    m_offset = offset;
    m_step = int32_t(std::llround(4294967296.0 * baud / rate));
    m_pll = 0;
    m_prev = false;
}

void Slicer::push(float v)
{
    const bool hi = v > m_offset;
    const int32_t prev = m_pll;
    m_pll = int32_t(uint32_t(m_pll) + uint32_t(m_step));
    if (prev > 0 && m_pll < 0)
        m_cb(hi ? 1 : 0);
    if (hi != m_prev)
        m_pll = int32_t(float(m_pll) * 0.8f);
    m_prev = hi;
}

void ToneFsk::configure(double rate, double centerHz, double shiftHz, double baud, std::function<void(int)> cb)
{
    m_nco.setFrequency(-centerHz, rate);
    m_lp.configure(dsp::designLowpass(int(rate / baud * 4) | 1, shiftHz + 0.5 * baud, rate), 1);
    m_disc.configure(rate, shiftHz);
    m_slice.configure(rate, baud, std::move(cb));
    m_ring.assign(size_t(std::max(1.0, rate / baud * 0.6)), 0.f);
    m_sum = 0;
    m_rp = 0;
}

void ToneFsk::process(const float* x, size_t n)
{
    m_in.resize(n);
    m_bb.resize(n);
    m_d.resize(n);
    for (size_t i = 0; i < n; ++i)
        m_in[i] = dsp::cf(x[i], 0);
    m_nco.mix(m_in.data(), m_in.data(), n);
    const size_t k = m_lp.process(m_in.data(), n, m_bb.data());
    m_disc.process(m_bb.data(), k, m_d.data());
    for (size_t i = 0; i < k; ++i) {
        m_ring[m_rp] = std::clamp(m_d[i], -3.f, 3.f);
        m_rp = (m_rp + 1) % m_ring.size();
        m_sum = 0;
        for (float r : m_ring)
            m_sum += r;
        m_slice.push(m_sum);
    }
}

// ------------------------------------------------------------ AIS

void Ais::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_ring.assign(size_t(std::max(1.0, std::round(rate / 9600))), 0.f);
    m_sum = 0;
    m_rp = 0;
    for (int i = 0; i < kSlicers; ++i) {
        m_hdlc[size_t(i)].reset();
        m_hdlc[size_t(i)].setCallback([this](const QByteArray& f) {
            if (f.size() > 130 || (f == m_last && m_n - m_lastAt < 20000))   // the other slicers hear it too
                return;
            m_last = f;
            m_lastAt = m_n;
            const QString s = describeAis(f);
            if (!s.isEmpty())
                m_report(QStringLiteral("AIS"), s);
        });
        m_slice[size_t(i)].configure(rate, 9600, [this, i](int b) { m_hdlc[size_t(i)].pushLineBit(b); },
                                     float(i - kSlicers / 2) * 0.15f * float(m_ring.size()));
    }
}

void Ais::process(const float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i, ++m_n) {
        m_ring[m_rp] = x[i];
        m_rp = (m_rp + 1) % m_ring.size();
        float s = 0;
        for (float v : m_ring)
            s += v;
        for (Slicer& sl : m_slice)
            sl.push(s);
    }
}

QString describeAis(const QByteArray& p)
{
    const int nbits = int(p.size()) * 8;
    auto u = [&](int at, int len) -> uint32_t {
        uint32_t v = 0;
        for (int i = at; i < at + len; ++i)
            v = (v << 1) | (i < nbits ? (uint8_t(p[i / 8]) >> (7 - i % 8)) & 1u : 0u);
        return v;
    };
    auto s = [&](int at, int len) -> int { return int(u(at, len) << (32 - len)) >> (32 - len); };
    auto text = [&](int at, int chars) {
        QString t;
        for (int i = 0; i < chars; ++i) {
            const uint32_t c = u(at + 6 * i, 6);
            if (c == 0)
                break;
            t += QLatin1Char(char(c < 32 ? c + 64 : c));
        }
        return t.trimmed();
    };
    if (nbits < 72)
        return {};
    const int type = int(u(0, 6));
    if (type < 1 || type > 27)
        return {};
    QStringList o{QStringLiteral("MMSI %1").arg(u(8, 30), 9, 10, QLatin1Char('0'))};
    auto pos = [&](int at) {
        const double lon = s(at, 28) / 600000.0, lat = s(at + 28, 27) / 600000.0;
        if (std::fabs(lon) <= 180 && std::fabs(lat) <= 90)
            o << QStringLiteral("%1, %2").arg(lat, 0, 'f', 5).arg(lon, 0, 'f', 5);
    };
    auto speed = [&](int sog, int cog) {
        if (u(sog, 10) != 1023)
            o << QStringLiteral("%1 kn").arg(u(sog, 10) / 10.0, 0, 'f', 1);
        if (u(cog, 12) < 3600)
            o << QStringLiteral("course %1°").arg(u(cog, 12) / 10.0, 0, 'f', 0);
    };
    auto field = [&](const char* name, const QString& v) {
        if (!v.isEmpty())
            o << QStringLiteral("%1 %2").arg(QLatin1String(name), v);
    };
    QString what;
    if (type <= 3 && nbits >= 168) {
        what = QStringLiteral("ship position");
        pos(61);
        speed(50, 116);
    } else if (type == 4 && nbits >= 168) {
        what = QStringLiteral("base station");
        pos(79);
    } else if (type == 5 && nbits >= 422) {
        what = QStringLiteral("ship and voyage");
        field("name", text(112, 20));
        field("call sign", text(70, 7));
        field("destination", text(302, 20));
        o << QStringLiteral("type %1").arg(u(232, 8));
    } else if ((type == 18 || type == 19) && nbits >= 168) {
        what = QStringLiteral("small-craft position");
        pos(57);
        speed(46, 112);
        if (type == 19)
            field("name", text(143, 20));
    } else if (type == 21 && nbits >= 272) {
        what = QStringLiteral("navigation aid");
        field("name", text(43, 20));
        pos(164);
    } else if (type == 24 && nbits >= 160) {
        what = QStringLiteral("static data");
        if (u(38, 2) == 0)
            field("name", text(40, 20));
        else
            field("call sign", text(90, 7));
    } else if (type == 14) {
        what = QStringLiteral("safety broadcast");
        field("text", text(40, (nbits - 40) / 6));
    } else {
        what = QStringLiteral("message");
    }
    return QStringLiteral("type %1 %2 · %3 · raw %4").arg(type).arg(what, o.join(QStringLiteral(" · ")), QString::fromLatin1(p.toHex()));
}

// ------------------------------------------------------------ ACARS

void Acars::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_state = 0;
    m_reg = 0;
    m_fsk.configure(rate, 1800, 600, 2400, [this](int h) { bit(h); });
}

// 2400 Hz: the same bit again; 1200 Hz: the other one.
void Acars::bit(int high)
{
    if (!high)
        m_level ^= 1;
    if (m_state == 0) {
        m_reg = (m_reg >> 1) | (uint32_t(m_level) << 31);
        // SYN SYN SOH, lowest bit first (which of the two levels is 1 is unknown)
        const uint32_t r = m_reg >> 8;
        if (r == 0x011616 || r == (~0x011616u & 0xFFFFFF)) {
            m_flip = r == 0x011616 ? 0 : 1;
            m_state = 1;
            m_nbits = 0;
            m_tail = 0;
            m_buf.clear();
        }
        return;
    }
    m_cur = uint8_t((m_cur >> 1) | ((m_level ^ m_flip) << 7));
    if (++m_nbits & 7)
        return;
    m_buf.append(char(m_cur));
    if (m_tail) {
        if (--m_tail == 0) {
            finish();
            m_state = 0;
        }
        return;
    }
    const uint8_t c = m_cur & 0x7F;
    if (m_buf.size() > 11 && (c == 0x03 || c == 0x17))
        m_tail = 2;   // the block check
    if (m_buf.size() > 260)
        m_state = 0;
}

void Acars::finish()
{
    uint16_t crc = 0;   // CRC-CCITT, lowest bit first; 0 over text + check
    for (char ch : m_buf) {
        crc ^= uint8_t(ch);
        for (int i = 0; i < 8; ++i)
            crc = uint16_t((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
    }
    if (crc != 0)
        return;
    QByteArray t = m_buf.left(m_buf.size() - 3);
    for (char& c : t)
        c = char(c & 0x7F);
    if (t.size() < 11)
        return;
    QString reg = clean(t.mid(1, 7));
    while (reg.startsWith(QLatin1Char('.')))
        reg.remove(0, 1);
    QStringList o;
    if (!reg.isEmpty())
        o << QStringLiteral("aircraft %1").arg(reg);
    o << QStringLiteral("label %1").arg(clean(t.mid(9, 2)));
    QByteArray body = t.mid(12);
    if (body.startsWith('\x02')) {
        body.remove(0, 1);
        const uint8_t block = uint8_t(t[11]);
        if (block >= '0' && block <= '9' && body.size() >= 10) {   // downlink
            o << QStringLiteral("flight %1").arg(clean(body.mid(4, 6))) << QStringLiteral("msg %1").arg(clean(body.left(4)));
            body.remove(0, 10);
        }
    }
    const QString text = clean(body);
    if (!text.isEmpty())
        o << text;
    m_report(QStringLiteral("ACARS"), o.join(QStringLiteral(" · ")));
}

// ------------------------------------------------------------ MDC-1200

void Mdc1200::configure(double rate, Report r)
{
    m_report = std::move(r);
    m_left = 0;
    m_reg = 0;
    m_fsk.configure(rate, 1500, 300, 1200, [this](int h) { bit(h); });
}

uint16_t Mdc1200::crc(const uint8_t* p, int n)
{
    uint16_t c = 0;   // reflected CCITT, inverted
    for (int i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k)
            c = uint16_t((c >> 1) ^ ((c & 1) ? 0x8408 : 0));
    }
    return uint16_t(~c);
}

// 1800 Hz: the other bit; 1200 Hz: the same one again.
void Mdc1200::bit(int high)
{
    if (high)
        m_level ^= 1;
    if (m_left == 0) {
        constexpr uint64_t kMask = 0xFFFFFFFFFFull, kSync = 0x07092A446Full;
        m_reg = ((m_reg << 1) | uint64_t(m_level)) & kMask;
        const int d = __builtin_popcountll(m_reg ^ kSync);
        if (d <= 4 || d >= 36) {
            m_flip = d <= 4 ? 0 : 1;
            m_left = 112;
        }
        return;
    }
    m_bits[size_t(112 - m_left)] = uint8_t(m_level ^ m_flip);
    if (--m_left)
        return;
    m_reg = 0;
    uint8_t data[14] = {};
    for (int i = 0, n = 0; i < 16; ++i)
        for (int j = 0; j < 7; ++j, ++n)
            if (m_bits[size_t(j * 16 + i)])
                data[n / 8] |= uint8_t(1u << (n % 8));
    if (crc(data, 4) != (data[4] | (data[5] << 8)))
        return;
    const int op = data[0], arg = data[1];
    QString what;
    switch (op) {
    case 0x01: what = (arg & 0x80) ? QStringLiteral("PTT ID (key-up)") : QStringLiteral("PTT ID (key-down)"); break;
    case 0x00: what = QStringLiteral("emergency"); break;
    case 0x20: what = QStringLiteral("emergency acknowledge"); break;
    case 0x2B: what = arg == 0x0C ? QStringLiteral("radio uninhibited") : QStringLiteral("radio inhibit"); break;
    case 0x22: what = QStringLiteral("status request"); break;
    case 0x46: what = QStringLiteral("status"); break;
    case 0x47: what = QStringLiteral("message"); break;
    case 0x63: what = QStringLiteral("radio check"); break;
    case 0x35: case 0x55: what = QStringLiteral("call alert / selective call"); break;
    default: what = QStringLiteral("operation 0x%1").arg(op, 2, 16, QLatin1Char('0')); break;
    }
    m_report(QStringLiteral("MDC-1200"), QStringLiteral("unit %1%2 · %3 · raw %4")
                 .arg(data[2], 2, 16, QLatin1Char('0')).arg(data[3], 2, 16, QLatin1Char('0'))
                 .arg(what, QString::fromLatin1(QByteArray(reinterpret_cast<char*>(data), 7).toHex())));
}

// ------------------------------------------------------------ M17 packets

namespace {
constexpr uint8_t kM17Random[46] = {0xD6, 0xB5, 0xE2, 0x30, 0x82, 0xFF, 0x84, 0x62, 0xBA, 0x4E, 0x96, 0x90, 0xD8, 0x98, 0xDD, 0x5D,
                                    0x0C, 0xC8, 0x52, 0x43, 0x91, 0x1D, 0xF8, 0x6E, 0x68, 0x2F, 0x35, 0xDA, 0x14, 0xEA, 0xCD, 0x76,
                                    0x19, 0x8D, 0xD5, 0x80, 0xD1, 0x33, 0x87, 0x13, 0x57, 0x18, 0x2D, 0x29, 0x78, 0xC3};
constexpr float kM17Link[8] = {3, 3, 3, 3, -3, -3, 3, -3};     // sync words, as symbols
constexpr float kM17Pkt[8] = {3, -3, 3, 3, -3, -3, -3, -3};
constexpr int kM17Sps = 10;                                     // 4800 symbols/s at 48 kHz
constexpr size_t kM17Body = 184 * kM17Sps;

uint16_t m17Crc(const QByteArray& b)
{
    uint16_t c = 0xFFFF;
    for (char ch : b) {
        c ^= uint16_t(uint8_t(ch) << 8);
        for (int i = 0; i < 8; ++i)
            c = uint16_t((c << 1) ^ ((c & 0x8000) ? 0x5935 : 0));
    }
    return c;
}

QString m17Call(const QByteArray& b)
{
    quint64 v = 0;
    for (char c : b)
        v = (v << 8) | uint8_t(c);
    if (v == 0xFFFFFFFFFFFFull)
        return QStringLiteral("ALL");
    QString s;
    for (; v; v /= 40)
        s += QLatin1Char(" ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/."[v % 40]);
    return s.trimmed();
}

// K=5, rate 1/2 Viterbi; soft > 0 means 1, 0 a punctured bit
std::vector<uint8_t> m17Viterbi(const std::vector<float>& soft)
{
    const size_t n = soft.size() / 2;
    std::vector<std::array<uint8_t, 16>> from(n);
    std::array<float, 16> m;
    m.fill(-1e9f);
    m[0] = 0;
    for (size_t t = 0; t < n; ++t) {
        std::array<float, 16> nm;
        nm.fill(-1e9f);
        for (unsigned s = 0; s < 16; ++s)
            for (unsigned b = 0; b < 2; ++b) {
                const unsigned r = (s << 1) | b, to = r & 15;
                const float v = m[s] + (__builtin_parity(r & 0x19) ? soft[2 * t] : -soft[2 * t])
                                + (__builtin_parity(r & 0x17) ? soft[2 * t + 1] : -soft[2 * t + 1]);
                if (v > nm[to]) {
                    nm[to] = v;
                    from[t][to] = uint8_t(s);
                }
            }
        m = nm;
    }
    std::vector<uint8_t> out(n);
    unsigned s = 0;   // flushed to zero
    for (size_t t = n; t-- > 0;) {
        out[t] = uint8_t(s & 1);
        s = from[t][s];
    }
    return out;
}

QByteArray packBits(const std::vector<uint8_t>& bits, int bytes)
{
    QByteArray b(bytes, 0);
    for (int i = 0; i < bytes * 8; ++i)
        b[i / 8] = char(b[i / 8] | (bits[size_t(i)] << (7 - i % 8)));
    return b;
}
} // namespace

void M17Packet::configure(Report r)
{
    m_report = std::move(r);
    // root raised cosine, alpha 0.5
    std::vector<float> h(81);
    double sum = 0;
    for (int i = 0; i < 81; ++i) {
        const double t = (i - 40) / double(kM17Sps), a = 0.5;
        double v;
        if (i == 40)
            v = 1 - a + 4 * a / M_PI;
        else if (std::fabs(std::fabs(4 * a * t) - 1) < 1e-6)
            v = a / M_SQRT2 * ((1 + 2 / M_PI) * std::sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * std::cos(M_PI / (4 * a)));
        else
            v = (std::sin(M_PI * t * (1 - a)) + 4 * a * t * std::cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
        h[size_t(i)] = float(v);
        sum += v;
    }
    for (float& v : h)
        v = float(v / sum);
    m_rrc.configure(std::move(h));
    m_buf.assign(8 * kM17Sps, 0.f);
    m_pos = m_buf.size();
    m_hit = {};
    m_next = -1;
}

void M17Packet::process(const float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i)
        m_buf.push_back(m_rrc.step(x[i]));
    // look for a sync word ending at each sample whose frame is complete
    for (; m_pos + kM17Body + kM17Sps < m_buf.size(); ++m_pos, ++m_n) {
        for (int k = 0; k < 2; ++k) {
            const float* p = k ? kM17Pkt : kM17Link;
            float ms = 0, mp = 0;
            for (int j = 0; j < 8; ++j) {
                ms += m_buf[m_pos - size_t((7 - j) * kM17Sps)] / 8;
                mp += p[j] / 8;
            }
            float ss = 1e-9f, sp = 0, pp = 0;
            for (int j = 0; j < 8; ++j) {
                const float a = m_buf[m_pos - size_t((7 - j) * kM17Sps)] - ms, b = p[j] - mp;
                ss += a * a;
                sp += a * b;
                pp += b * b;
            }
            const float score = sp / std::sqrt(ss * pp), gain = sp / pp;
            if (score > 0.93f && gain > 0.02f && score > m_hit.score)
                m_hit = {m_pos, score, gain, ms - gain * mp, k == 1};
        }
        // the best match within a symbol
        if (m_hit.score > 0 && m_pos >= m_hit.at + kM17Sps / 2) {
            frame(m_hit.packet, m_hit.at, m_hit.gain, m_hit.offset);
            m_hit = {};
        }
    }
    if (m_pos > 20000 && m_hit.score == 0) {
        const size_t cut = m_pos - 8 * kM17Sps;
        m_buf.erase(m_buf.begin(), m_buf.begin() + long(cut));
        m_pos -= cut;
    }
}

void M17Packet::frame(bool packet, size_t at, float gain, float offset)
{
    std::array<float, 368> rx;
    for (size_t k = 0; k < 184; ++k) {
        const float s = (m_buf[at + (k + 1) * kM17Sps] - offset) / gain;   // +-1, +-3
        rx[2 * k] = std::clamp(-s, -2.f, 2.f);
        rx[2 * k + 1] = std::clamp(std::fabs(s) - 2, -1.f, 1.f);
    }
    std::array<float, 368> d;   // derandomised, deinterleaved
    for (int i = 0; i < 368; ++i) {
        const int j = (45 * i + 92 * i * i) % 368;
        d[size_t(i)] = ((kM17Random[j / 8] >> (7 - j % 8)) & 1) ? -rx[size_t(j)] : rx[size_t(j)];
    }
    std::vector<float> coded;
    size_t used = 0;
    const size_t want = packet ? 420 : 488;
    for (size_t i = 0; i < want; ++i) {
        const size_t q = i % 61;
        const bool sent = packet ? i % 8 != 7 : (q == 0 || (q - 1) % 4 != 1);
        coded.push_back(sent && used < 368 ? d[used++] : 0.f);
    }
    const std::vector<uint8_t> bits = m17Viterbi(coded);
    if (!packet) {
        link(bits);
        return;
    }
    if (m_next < 0 || m_n - m_linkAt > 48000 * 2)
        return;
    const QByteArray b = packBits(bits, 25);
    const bool last = bits[200];
    int count = 0;
    for (int i = 201; i < 206; ++i)
        count = count * 2 + bits[size_t(i)];
    if (!last && count != m_next)
        return;
    m_linkAt = m_n;
    m_data += last ? b.left(std::clamp(count, 1, 25)) : b;
    ++m_next;
    if (!last)
        return;
    m_next = -1;
    if (m_data.size() < 4 || m17Crc(m_data) != 0)
        return;
    const QByteArray body = m_data.chopped(2);
    QString what;
    if (m_encrypted)
        what = QStringLiteral("encrypted packet, %1 bytes").arg(body.size());
    else if (body[0] == 0x05)   // SMS: UTF-8, zero-terminated
        what = QStringLiteral("message: %1").arg(QString::fromUtf8(body.mid(1).constData()).simplified());
    else
        what = QStringLiteral("packet: %1").arg(QString::fromLatin1(body.toHex()));
    m_report(QStringLiteral("M17"), QStringLiteral("%1 to %2 · %3").arg(m_from, m_to, what));
}

bool M17Packet::link(const std::vector<uint8_t>& bits)
{
    const QByteArray b = packBits(bits, 30);
    if (m17Crc(b) != 0)
        return false;
    const int type = (uint8_t(b[12]) << 8) | uint8_t(b[13]);
    m_to = m17Call(b.left(6));
    m_from = m17Call(b.mid(6, 6));
    m_encrypted = (type >> 3) & 3;
    m_linkAt = m_n;
    m_data.clear();
    m_next = (type & 1) ? -1 : 0;   // 1: a voice stream
    return true;
}

// ------------------------------------------------------------ CTCSS, DCS

namespace {
constexpr double kTones[] = {67.0, 69.3, 71.9, 74.4, 77.0, 79.7, 82.5, 85.4, 88.5, 91.5, 94.8, 97.4, 100.0, 103.5, 107.2, 110.9, 114.8,
                             118.8, 123.0, 127.3, 131.8, 136.5, 141.3, 146.2, 151.4, 156.7, 162.2, 167.9, 173.8, 179.9, 186.2, 192.8,
                             203.5, 206.5, 210.7, 218.1, 225.7, 229.1, 233.6, 241.8, 250.3, 254.1};
// written as octal codes
constexpr int kDcs[] = {023, 025, 026, 031, 032, 036, 043, 047, 051, 053, 054, 065, 071, 072, 073, 074, 0114, 0115, 0116, 0122, 0125, 0131, 0132,
                        0134, 0143, 0145, 0152, 0155, 0156, 0162, 0165, 0172, 0174, 0205, 0212, 0223, 0225, 0226, 0243, 0244, 0245, 0246,
                        0251, 0252, 0255, 0261, 0263, 0265, 0266, 0271, 0274, 0306, 0311, 0315, 0325, 0331, 0332, 0343, 0346, 0351, 0356,
                        0364, 0365, 0371, 0411, 0412, 0413, 0423, 0431, 0432, 0445, 0446, 0452, 0454, 0455, 0462, 0464, 0465, 0466, 0503,
                        0506, 0516, 0523, 0526, 0532, 0546, 0565, 0606, 0612, 0624, 0627, 0631, 0632, 0654, 0662, 0664, 0703, 0712, 0723,
                        0731, 0732, 0734, 0743, 0754};
} // namespace

uint32_t dcsWord(int code)
{
    const uint32_t d = 0x800u | uint32_t(code & 0x1FF);
    uint32_t r = d << 11;   // Golay (23,12)
    for (int i = 22; i > 10; --i)
        if (r >> i & 1)
            r ^= 0xC75u << (i - 11);
    return (r << 12) | d;
}

void Subtone::configure(double rate, Report r)
{
    m_report = std::move(r);
    const int dec = int(rate / 1000);
    m_rate = rate / dec;
    m_lp.configure(dsp::designLowpass(dec * 10 + 1, 270, rate), dec);
    m_win.clear();
    m_lastTone = -1;
    m_hits = 0;
    m_hitCode = -1;
    m_slice.configure(m_rate, 134.4, [this](int b) { bit(b); });
}

void Subtone::process(const float* x, size_t n)
{
    m_in.resize(n);
    m_out.resize(n);
    for (size_t i = 0; i < n; ++i)
        m_in[i] = dsp::cf(x[i], 0);
    const size_t k = m_lp.process(m_in.data(), n, m_out.data());
    for (size_t i = 0; i < k; ++i) {
        const float v = m_out[i].real();
        m_dc += 0.003f * (v - m_dc);
        m_slice.push(v - m_dc);
        m_win.push_back(v - m_dc);
        if (m_win.size() >= size_t(m_rate)) {
            window();
            m_win.clear();
        }
    }
}

void Subtone::window()
{
    double total = 1e-9;
    for (float v : m_win)
        total += double(v) * v;
    int best = -1;
    double bp = 0;
    for (int i = 0; i < int(std::size(kTones)); ++i) {
        const double p = goertzel(m_win.data(), m_win.size(), kTones[i], m_rate);
        if (p > bp) {
            bp = p;
            best = i;
        }
    }
    // the tone's share of everything below 270 Hz
    if (bp * 2 / double(m_win.size()) / total < 0.7)
        best = -1;
    if (best >= 0 && best == m_lastTone)
        m_report(QStringLiteral("CTCSS"), QStringLiteral("tone %1 Hz").arg(kTones[best], 0, 'f', 1));
    m_lastTone = best;
}

void Subtone::bit(int b)
{
    static const std::vector<std::pair<uint32_t, int>> words = [] {
        std::vector<std::pair<uint32_t, int>> w;
        for (int c : kDcs)
            w.emplace_back(dcsWord(c), c);
        return w;
    }();
    ++m_bits;
    m_reg = ((m_reg >> 1) | (uint32_t(b) << 22)) & 0x7FFFFF;
    for (const auto& [word, code] : words) {
        if (word != m_reg)
            continue;
        const bool next = code == m_hitCode && m_bits - m_hitAt == 23;
        m_hits = next ? m_hits + 1 : 1;
        m_hitCode = code;
        m_hitAt = m_bits;
        if (m_hits >= 3 && m_hits % 6 == 3)
            m_report(QStringLiteral("DCS"), QStringLiteral("code %1").arg(code, 3, 8, QLatin1Char('0')));
        return;
    }
}

// ------------------------------------------------------------ RDS

namespace {
constexpr uint16_t kOffsets[5] = {0x0FC, 0x198, 0x168, 0x1B4, 0x350};   // A B C D C'

const char* const kPty[32] = {"", "News", "Information", "Sports", "Talk", "Rock", "Classic rock", "Adult hits", "Soft rock", "Top 40", "Country",
                              "Oldies", "Soft", "Nostalgia", "Jazz", "Classical", "R&B", "Soft R&B", "Language", "Religious music",
                              "Religious talk", "Personality", "Public", "College", "Spanish talk", "Spanish music", "Hip hop", "", "",
                              "Weather", "Emergency test", "Emergency"};

// North American call sign from the programme identification code
QString callFromPi(int pi)
{
    if (pi < 0x1000 || pi >= 0x994F)
        return {};
    const bool w = pi >= 0x54A8;
    int v = pi - (w ? 0x54A8 : 0x1000);
    QString s = w ? QStringLiteral("W") : QStringLiteral("K");
    s += QLatin1Char(char('A' + v / 676 % 26));
    s += QLatin1Char(char('A' + v / 26 % 26));
    s += QLatin1Char(char('A' + v % 26));
    return s;
}
} // namespace

uint16_t Rds::checkword(uint16_t data)
{
    uint32_t r = uint32_t(data) << 10;
    for (int i = 25; i >= 10; --i)
        if (r >> i & 1)
            r ^= 0x5B9u << (i - 10);
    return uint16_t(r & 0x3FF);
}

void Rds::configure(double rate, Report r)
{
    m_report = std::move(r);
    const int dec = int(rate / 16000);
    const double fs = rate / dec;
    m_nco.reset();
    m_nco.setFrequency(-57000, rate);
    m_lp.configure(dsp::designLowpass(257, 2200, rate), dec);
    m_sps = fs / 1187.5;
    m_w.resize(size_t(std::lround(m_sps)));
    for (size_t k = 0; k < m_w.size(); ++k)
        m_w[k] = float(std::sin(2 * M_PI * (double(k) + 0.5) / double(m_w.size())));
    m_ring.assign(m_w.size(), 0.f);
    m_rp = 0;
    m_phase = m_freq = m_clk = 0;
    m_energy.fill(0);
    m_sync = false;
    m_matchBlock = -1;
    m_pi = -1;
    m_ab = -1;
    m_ps = QByteArray(8, ' ');
    m_psPrev.clear();
    m_rt = QByteArray(64, ' ');
    m_psSeen = m_rtSeen = 0;
    m_psSent.clear();
    m_rtSent.clear();
    m_infoSent.clear();
}

void Rds::process(const float* x, size_t n)
{
    m_in.resize(n);
    m_bb.resize(n);
    for (size_t i = 0; i < n; ++i)
        m_in[i] = dsp::cf(x[i], 0);
    m_nco.mix(m_in.data(), m_in.data(), n);
    const size_t k = m_lp.process(m_in.data(), n, m_bb.data());
    for (size_t i = 0; i < k; ++i) {
        // Costas loop on the suppressed 57 kHz carrier
        const dsp::cf y = m_bb[i] * dsp::cf(float(std::cos(m_phase)), float(-std::sin(m_phase)));
        const float mag = std::abs(y);
        m_mag += 0.002f * (mag - m_mag);
        const double err = std::clamp(double(y.real() * y.imag()) / (double(m_mag) * m_mag + 1e-12), -1.0, 1.0);
        m_freq = std::clamp(m_freq + 1e-5 * err, -0.02, 0.02);
        m_phase = std::remainder(m_phase + m_freq + 0.01 * err, 2 * M_PI);
        // matched filter for one biphase symbol
        m_ring[m_rp] = y.real();
        m_rp = (m_rp + 1) % m_ring.size();
        float mf = 0;
        for (size_t t = 0; t < m_w.size(); ++t)
            mf += m_w[t] * m_ring[(m_rp + t) % m_ring.size()];
        // symbol timing: the point in the symbol where the filter's output is largest
        m_clk += 1 / m_sps;
        if (m_clk >= 1)
            m_clk -= 1;
        const int bin = int(m_clk * 16) & 15;
        m_energy[size_t(bin)] += 0.01f * (std::fabs(mf) - m_energy[size_t(bin)]);
        ++m_since;
        // Only a clearly better point moves the sampling point (moving it can
        // lose a bit); a slow drift is followed by trimming the clock.
        const int top = int(std::max_element(m_energy.begin(), m_energy.end()) - m_energy.begin());
        if (m_energy[size_t(top)] > 1.2f * m_energy[size_t(m_bestBin)])
            m_bestBin = top;
        const int best = m_bestBin;
        const bool passed = ((bin - best + 16) & 15) < 8 && ((m_lastBin - best + 16) & 15) >= 8;
        m_lastBin = bin;
        if (passed && m_since > 0.6 * m_sps) {
            m_since = 0;
            m_clk += m_energy[size_t((best + 1) & 15)] > m_energy[size_t((best + 15) & 15)] ? -3e-4 : 3e-4;
            const int b = mf > 0;
            pushBit(b ^ m_prevBit);
            m_prevBit = b;
        }
    }
}

void Rds::pushBit(int b)
{
    m_reg = ((m_reg << 1) | uint32_t(b)) & 0x3FFFFFF;
    ++m_n;
    const uint16_t data = uint16_t(m_reg >> 10), chk = uint16_t(m_reg & 0x3FF);
    if (!m_sync) {
        const uint16_t o = checkword(data) ^ chk;
        for (int t = 0; t < 5; ++t) {
            if (o != kOffsets[t])
                continue;
            const int blk = t == 4 ? 2 : t;
            const quint64 gap = m_n - m_matchAt;
            if (m_matchBlock >= 0 && gap % 26 == 0 && gap <= 26 * 6 && int((quint64(m_matchBlock) + gap / 26) & 3) == blk) {
                m_sync = true;
                m_count = 0;
                m_block = (blk + 1) & 3;
                m_bad = m_total = 0;
                std::fill(m_ok, m_ok + 4, false);
            }
            m_matchAt = m_n;
            m_matchBlock = blk;
            break;
        }
        return;
    }
    if (++m_count < 26)
        return;
    m_count = 0;
    const uint16_t o = checkword(data) ^ chk;
    const bool good = o == kOffsets[m_block] || (m_block == 2 && o == kOffsets[4]);
    m_g[m_block] = data;
    m_ok[m_block] = good;
    ++m_total;
    m_bad += good ? 0 : 1;
    if (m_block == 3) {
        group(m_g, m_ok);
        std::fill(m_ok, m_ok + 4, false);
    }
    m_block = (m_block + 1) & 3;
    if (m_total >= 50) {
        if (m_bad > 40) {
            m_sync = false;
            m_matchBlock = -1;
        }
        m_total = m_bad = 0;
    }
}

void Rds::group(const uint16_t* b, const bool* ok)
{
    if (!ok[1])
        return;
    if (ok[0])
        m_pi = b[0];
    const int type = b[1] >> 12, ver = (b[1] >> 11) & 1, pty = (b[1] >> 5) & 31;
    if (m_pi >= 0) {
        const QString call = callFromPi(m_pi);
        const QString info = QStringLiteral("station ID %1%2%3").arg(m_pi, 4, 16, QLatin1Char('0'))
                                 .arg(call.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(call),
                                      kPty[pty][0] ? QStringLiteral(" · %1").arg(QLatin1String(kPty[pty])) : QString());
        if (info != m_infoSent || ++m_groups % 57 == 0) {   // repeated every 5 s: still there
            m_infoSent = info;
            m_report(QStringLiteral("RDS"), info);
        }
    }
    if (type == 0 && ok[3]) {
        const int at = b[1] & 3;
        m_ps[at * 2] = char(b[3] >> 8);
        m_ps[at * 2 + 1] = char(b[3] & 0xFF);
        m_psSeen |= 1u << at;
        if (at == 3 && m_psSeen == 15) {
            const QString ps = clean(m_ps);
            if (m_ps == m_psPrev && ps != m_psSent && !ps.isEmpty()) {
                m_psSent = ps;
                m_report(QStringLiteral("RDS"), QStringLiteral("name: %1").arg(ps));
            }
            m_psPrev = m_ps;
            m_psSeen = 0;
        }
    } else if (type == 2 && ver == 0) {
        const int at = b[1] & 15, ab = (b[1] >> 4) & 1;
        if (ab != m_ab) {
            m_ab = ab;
            m_rt = QByteArray(64, ' ');
            m_rtSeen = 0;
        }
        if (!ok[2] || !ok[3])
            return;
        const char c[4] = {char(b[2] >> 8), char(b[2] & 0xFF), char(b[3] >> 8), char(b[3] & 0xFF)};
        if (m_rt.mid(at * 4, 4) != QByteArray(c, 4) && m_rt.mid(at * 4, 4) != "    ") {
            m_rt = QByteArray(64, ' ');   // a new text (not every station toggles the flag for it)
            m_rtSeen = 0;
        }
        m_rt.replace(at * 4, 4, QByteArray(c, 4));
        m_rtSeen |= 1u << at;
        const int end = int(m_rt.indexOf('\r'));
        const int segs = end >= 0 ? end / 4 + 1 : 16;
        const uint32_t need = (1u << segs) - 1;
        if ((m_rtSeen & need) == need) {
            const QString rt = clean(end >= 0 ? m_rt.left(end) : m_rt);
            if (rt != m_rtSent && !rt.isEmpty()) {
                m_rtSent = rt;
                m_report(QStringLiteral("RDS"), QStringLiteral("text: %1").arg(rt));
            }
            m_rtSeen = 0;
        }
    }
}

// ------------------------------------------------------------ symbol rate

int estimateBaud(const std::vector<float>& x, double rate)
{
    if (x.size() < size_t(rate / 4))
        return 0;
    static constexpr int kRates[] = {1200, 2400, 3600, 4800, 6000, 9600};
    int best = 0;
    double bestRatio = 0;
    double ratios[std::size(kRates)] = {};
    // an FFT of the (zero-padded) stretch: every rate's line and its surroundings at once
    constexpr int kN = 65536;
    static const dsp::Fft fft(kN);
    std::vector<dsp::cf> y(kN);
    const double binHz = rate / kN;
    for (size_t ri = 0; ri < std::size(kRates); ++ri) {
        const int r = kRates[ri];
        // transitions line up with the symbol clock: a spectral line at the symbol rate
        const size_t d = size_t(std::max(1.0, rate / r / 2));
        const size_t n = std::min(x.size() - d, size_t(kN));
        double mean = 0;
        for (size_t i = 0; i < n; ++i) {
            const float v = x[i + d] - x[i];
            y[i] = dsp::cf(v * v, 0);
            mean += double(v * v);
        }
        mean /= double(n);
        for (size_t i = 0; i < n; ++i)
            y[i] -= dsp::cf(float(mean), 0);
        std::fill(y.begin() + long(n), y.end(), dsp::cf());
        fft.forward(y.data());
        const long k0 = std::lround(r / binHz);
        double line = 0;
        for (long k = k0 - 2; k <= k0 + 2; ++k)
            line = std::max(line, double(std::norm(y[size_t(k)])));
        std::vector<double> side;
        for (long k = long(20 / binHz); k < long(100 / binHz); ++k) {
            side.push_back(std::norm(y[size_t(k0 + k)]));
            side.push_back(std::norm(y[size_t(k0 - k)]));
        }
        std::nth_element(side.begin(), side.begin() + long(side.size() / 2), side.end());
        const double ratio = line / (side[side.size() / 2] + 1e-12);
        ratios[ri] = ratio;
        if (ratio > bestRatio) {
            bestRatio = ratio;
            best = r;
        }
    }
    if (bestRatio <= 60)
        return 0;
    // The clock also makes lines at multiples of its rate, often stronger ones,
    // but none at fractions of it: the slowest rate that fits is the real one.
    for (size_t ri = 0; ri < std::size(kRates); ++ri)
        if (best % kRates[ri] == 0 && ratios[ri] > (best == 2 * kRates[ri] ? 25 : 60))
            return kRates[ri];
    return best;
}

} // namespace sdrint::decode
