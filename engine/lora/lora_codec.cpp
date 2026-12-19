// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/lora_codec.h"

#include <algorithm>

namespace sdrint::lora {

namespace {

int mod(int a, int b) { return ((a % b) + b) % b; }

// Header checksum bits c4..c0 over the first three header nibbles.
int headerChecksum(int n0, int n1, int n2)
{
    auto b = [](int v, int bit) { return (v >> bit) & 1; };
    const int c4 = b(n0, 3) ^ b(n0, 2) ^ b(n0, 1) ^ b(n0, 0);
    const int c3 = b(n0, 3) ^ b(n1, 3) ^ b(n1, 2) ^ b(n1, 1) ^ b(n2, 0);
    const int c2 = b(n0, 2) ^ b(n1, 3) ^ b(n1, 0) ^ b(n2, 3) ^ b(n2, 1);
    const int c1 = b(n0, 1) ^ b(n1, 2) ^ b(n1, 0) ^ b(n2, 2) ^ b(n2, 1) ^ b(n2, 0);
    const int c0 = b(n0, 0) ^ b(n1, 1) ^ b(n2, 3) ^ b(n2, 2) ^ b(n2, 1) ^ b(n2, 0);
    return (c4 << 4) | (c3 << 3) | (c2 << 2) | (c1 << 1) | c0;
}

uint16_t crc16Ccitt(const uint8_t* d, int n)
{
    uint16_t crc = 0;
    for (int i = 0; i < n; ++i) {
        uint8_t b = d[i];
        for (int k = 0; k < 8; ++k) {
            if (((crc & 0x8000) >> 8) ^ (b & 0x80))
                crc = uint16_t((crc << 1) ^ 0x1021);
            else
                crc = uint16_t(crc << 1);
            b = uint8_t(b << 1);
        }
    }
    return crc;
}

// One interleaving block: sfApp codewords of cwLen bits <-> cwLen symbols of sfApp bits.
std::vector<int> interleave(const std::vector<uint8_t>& cw, int sfApp, int cwLen)
{
    std::vector<int> sym(size_t(cwLen), 0);
    for (int i = 0; i < cwLen; ++i)
        for (int j = 0; j < sfApp; ++j) {
            const int k = mod(i - j - 1, sfApp);
            const int bit = (cw[size_t(k)] >> (cwLen - 1 - i)) & 1;
            sym[size_t(i)] |= bit << (sfApp - 1 - j);
        }
    return sym;
}

std::vector<uint8_t> deinterleave(const int* sym, int sfApp, int cwLen)
{
    std::vector<uint8_t> cw(size_t(sfApp), 0);
    for (int i = 0; i < cwLen; ++i)
        for (int j = 0; j < sfApp; ++j) {
            const int bit = (sym[i] >> (sfApp - 1 - j)) & 1;
            const int k = mod(i - j - 1, sfApp);
            cw[size_t(k)] = uint8_t(cw[size_t(k)] | (bit << (cwLen - 1 - i)));
        }
    return cw;
}

// raw FFT argmax -> sfApp-bit interleaver symbol
int symbolValue(int raw, int sf, bool reduced)
{
    const int n = 1 << sf;
    int v = mod(raw - 1, n);
    if (reduced)
        v >>= 2;
    return grayEncode(v);
}

// interleaver symbol (sfApp bits) -> chirp id to transmit
int chirpId(int v, int sf, bool reduced)
{
    const int n = 1 << sf;
    int w = v;
    if (reduced) {
        const int sfApp = sf - 2;
        int parity = 0;
        for (int b = 0; b < sfApp; ++b)
            parity ^= (v >> b) & 1;
        w = (v << 2) | (parity << 1);
    }
    return mod(grayDecode(w) + 1, n);
}

} // namespace

bool autoLdro(int sf, double bw) { return double(1 << sf) * 1e3 / bw > 16.0; }

uint8_t whiteningByte(int index)
{
    static uint8_t table[256];
    static bool init = false;
    if (!init) {
        uint8_t r = 0xFF;
        for (int i = 0; i < 256; ++i) {
            table[i] = r;
            const int fb = ((r >> 7) ^ (r >> 5) ^ (r >> 4) ^ (r >> 3)) & 1;
            r = uint8_t((r << 1) | fb);
        }
        init = true;
    }
    return table[index & 0xFF];
}

uint16_t payloadCrc(const QByteArray& payload)
{
    const auto* d = reinterpret_cast<const uint8_t*>(payload.constData());
    const int n = int(payload.size());
    if (n < 2)
        return crc16Ccitt(d, n);
    uint16_t crc = crc16Ccitt(d, n - 2);
    crc = uint16_t(crc ^ d[n - 1] ^ (d[n - 2] << 8));
    return crc;
}

int grayEncode(int x) { return x ^ (x >> 1); }

int grayDecode(int x)
{
    int r = x;
    for (int s = x >> 1; s; s >>= 1)
        r ^= s;
    return r;
}

uint8_t hammingEncode(uint8_t nib, int cr)
{
    const int d0 = nib & 1, d1 = (nib >> 1) & 1, d2 = (nib >> 2) & 1, d3 = (nib >> 3) & 1;
    if (cr == 1)
        return uint8_t((d0 << 4) | (d1 << 3) | (d2 << 2) | (d3 << 1) | (d0 ^ d1 ^ d2 ^ d3));
    const int p0 = d0 ^ d1 ^ d2, p1 = d1 ^ d2 ^ d3, p2 = d0 ^ d1 ^ d3, p3 = d0 ^ d2 ^ d3;
    const int full = (d0 << 7) | (d1 << 6) | (d2 << 5) | (d3 << 4) | (p0 << 3) | (p1 << 2) | (p2 << 1) | p3;
    return uint8_t(full >> (4 - cr));
}

uint8_t hammingDecode(uint8_t cw, int cr, bool* corrected)
{
    const int len = 4 + cr;
    auto c = [&](int k) { return (cw >> (len - 1 - k)) & 1; };
    int nib = c(0) | (c(1) << 1) | (c(2) << 2) | (c(3) << 3);
    if (corrected)
        *corrected = false;
    bool tryFix = cr == 3;
    if (cr == 4) {
        int ones = 0;
        for (int k = 0; k < len; ++k)
            ones += c(k);
        tryFix = (ones % 2) == 1;   // even number of errors cannot be corrected
    }
    if (tryFix) {
        const int s0 = c(0) ^ c(1) ^ c(2) ^ c(4);
        const int s1 = c(1) ^ c(2) ^ c(3) ^ c(5);
        const int s2 = c(0) ^ c(1) ^ c(3) ^ c(6);
        int flip = -1;
        switch (s0 | (s1 << 1) | (s2 << 2)) {
        case 5: flip = 0; break;
        case 7: flip = 1; break;
        case 3: flip = 2; break;
        case 6: flip = 3; break;
        default: break;   // parity bit error or no error
        }
        if (flip >= 0) {
            nib ^= 1 << flip;
            if (corrected)
                *corrected = true;
        }
    }
    return uint8_t(nib);
}

std::vector<int> encodeFrame(const QByteArray& payload, const LoraParams& p)
{
    const int sf = p.sf;
    const int len = int(payload.size());
    std::vector<uint8_t> nib;
    const int n2 = (p.cr << 1) | (p.crc ? 1 : 0);
    const int chk = headerChecksum(len >> 4, len & 0xF, n2);
    nib.push_back(uint8_t(len >> 4));
    nib.push_back(uint8_t(len & 0xF));
    nib.push_back(uint8_t(n2));
    nib.push_back(uint8_t(chk >> 4));
    nib.push_back(uint8_t(chk & 0xF));
    for (int i = 0; i < len; ++i) {
        const uint8_t b = uint8_t(uint8_t(payload[i]) ^ whiteningByte(i));
        nib.push_back(b & 0x0F);
        nib.push_back(b >> 4);
    }
    if (p.crc) {
        const uint16_t crc = payloadCrc(payload);
        for (uint8_t b : {uint8_t(crc & 0xFF), uint8_t(crc >> 8)}) {
            nib.push_back(b & 0x0F);
            nib.push_back(b >> 4);
        }
    }
    std::vector<int> out;
    size_t pos = 0;
    bool first = true;
    while (pos < nib.size()) {
        const bool reduced = first || p.ldro;
        const int sfApp = reduced ? sf - 2 : sf;
        const int cr = first ? 4 : p.cr;
        const int cwLen = 4 + cr;
        std::vector<uint8_t> cw;
        for (int k = 0; k < sfApp; ++k) {
            const uint8_t n = pos < nib.size() ? nib[pos] : 0;
            ++pos;
            cw.push_back(hammingEncode(n, cr));
        }
        for (int v : interleave(cw, sfApp, cwLen))
            out.push_back(chirpId(v, sf, reduced));
        first = false;
    }
    return out;
}

LoraHeader decodeHeader(const std::vector<int>& raw, int sf, std::vector<uint8_t>* extra)
{
    LoraHeader h;
    if (raw.size() < 8 || sf < 7)
        return h;
    const int sfApp = sf - 2;
    int sym[8];
    for (int i = 0; i < 8; ++i)
        sym[i] = symbolValue(raw[size_t(i)], sf, true);
    const std::vector<uint8_t> cw = deinterleave(sym, sfApp, 8);
    std::vector<uint8_t> nib;
    for (uint8_t c : cw)
        nib.push_back(hammingDecode(c, 4, nullptr));
    h.length = (nib[0] << 4) | nib[1];
    h.crc = nib[2] & 1;
    h.cr = nib[2] >> 1;
    const int chk = ((nib[3] & 1) << 4) | nib[4];
    h.valid = chk == headerChecksum(nib[0], nib[1], nib[2]) && h.length > 0 && h.cr >= 1 && h.cr <= 4;
    if (extra)
        extra->assign(nib.begin() + 5, nib.end());
    return h;
}

int payloadSymbolCount(const LoraHeader& h, const LoraParams& p)
{
    const int nibbles = 2 * h.length + (h.crc ? 4 : 0);
    const int rem = std::max(0, nibbles - (p.sf - 7));
    const int sfApp = p.ldro ? p.sf - 2 : p.sf;
    const int blocks = (rem + sfApp - 1) / sfApp;
    return blocks * (4 + h.cr);
}

std::optional<LoraFrame> decodeFrame(const std::vector<int>& raw, const LoraParams& p)
{
    LoraFrame f;
    std::vector<uint8_t> nib;
    f.header = decodeHeader(raw, p.sf, &nib);
    if (!f.header.valid)
        return std::nullopt;
    const int need = 8 + payloadSymbolCount(f.header, p);
    if (int(raw.size()) < need)
        return std::nullopt;
    const int sfApp = p.ldro ? p.sf - 2 : p.sf;
    const int cwLen = 4 + f.header.cr;
    std::vector<int> sym(static_cast<size_t>(cwLen));
    for (int pos = 8; pos + cwLen <= need; pos += cwLen) {
        for (int i = 0; i < cwLen; ++i)
            sym[size_t(i)] = symbolValue(raw[size_t(pos + i)], p.sf, p.ldro);
        for (uint8_t c : deinterleave(sym.data(), sfApp, cwLen)) {
            bool fixed = false;
            nib.push_back(hammingDecode(c, f.header.cr, &fixed));
            f.correctedCodewords += fixed ? 1 : 0;
        }
    }
    const int len = f.header.length;
    if (int(nib.size()) < 2 * len + (f.header.crc ? 4 : 0))
        return std::nullopt;
    for (int i = 0; i < len; ++i) {
        const uint8_t b = uint8_t(nib[size_t(2 * i)] | (nib[size_t(2 * i + 1)] << 4));
        f.payload.append(char(b ^ whiteningByte(i)));
    }
    if (f.header.crc) {
        const int c0 = nib[size_t(2 * len)] | (nib[size_t(2 * len + 1)] << 4);
        const int c1 = nib[size_t(2 * len + 2)] | (nib[size_t(2 * len + 3)] << 4);
        f.crcOk = uint16_t(c0 | (c1 << 8)) == payloadCrc(f.payload);
    } else {
        f.crcOk = true;
    }
    return f;
}

} // namespace sdrint::lora
