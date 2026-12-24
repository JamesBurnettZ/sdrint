// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Reed-Solomon over GF(256), shortened codes with erasures: the error
// correction of UAT (978 MHz) and VDL Mode 2. The same algorithm as Phil
// Karn's libfec (Berlekamp-Massey, Chien search, Forney); the parity comes
// last, after the data.
#pragma once

#include <cstdint>
#include <vector>

namespace sdrint::decode {

class ReedSolomon {
public:
    // gfpoly: the field's polynomial (0x187 for UAT and VDL2); fcr: the first
    // root of the generator, in index form; prim: its primitive element;
    // nroots: parity bytes; pad: how much shorter than 255 the code is.
    ReedSolomon(int gfpoly, int fcr, int prim, int nroots, int pad);

    int length() const { return 255 - m_pad; }   // data and parity
    int dataLength() const { return length() - m_nroots; }
    int parityLength() const { return m_nroots; }

    // Corrects block (length() bytes) in place. erasures: positions known to
    // be wrong, from 0 at the start of the block. Returns how many bytes were
    // corrected, or -1 if it cannot be corrected.
    int decode(uint8_t* block, const std::vector<int>& erasures = {}) const;
    // The parity of data (dataLength() bytes), into parity (parityLength()).
    void encode(const uint8_t* data, uint8_t* parity) const;

private:
    int modnn(int x) const
    {
        while (x >= 255) {
            x -= 255;
            x = (x >> 8) + (x & 255);
        }
        return x;
    }
    int m_fcr, m_prim, m_iprim, m_nroots, m_pad;
    uint8_t m_alpha[256], m_index[256];
    std::vector<uint8_t> m_gen;   // index form
};

} // namespace sdrint::decode
