// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <complex>
#include <vector>

namespace sdrint::dsp {

using cf = std::complex<float>;

// In-place forward FFT of any power-of-two size >= 2 (the app uses 64 to
// 4096): an iterative radix-2 decimation-in-time FFT with precomputed
// bit-reversal table and per-stage twiddle tables (read in order, so the
// butterflies vectorise). Unscaled, exp(-i...).
class Fft {
public:
    explicit Fft(int n);
    ~Fft();
    Fft(const Fft&) = delete;
    Fft& operator=(const Fft&) = delete;
    int size() const { return m_n; }
    void forward(cf* data) const;
    static bool isPowerOfTwo(int n) { return n >= 2 && (n & (n - 1)) == 0; }

private:
    int m_n;
    std::vector<float> m_twiddle;  // per stage of length len: exp(-2*pi*i*k/len), k < len/2, as (re, im)
    std::vector<int> m_bitrev;
};

// Hann window of length n (periodic form, suited to spectral analysis).
std::vector<float> hannWindow(int n);

} // namespace sdrint::dsp
