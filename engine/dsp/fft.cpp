// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "dsp/fft.h"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace sdrint::dsp {

Fft::Fft(int n) : m_n(n)
{
    if (!isPowerOfTwo(n))
        throw std::invalid_argument("FFT size must be a power of two");
    for (int len = 4; len <= n; len <<= 1) {   // stage len = 2 needs no twiddles
        for (int k = 0; k < len / 2; ++k) {
            const double a = -2.0 * M_PI * k / len;
            m_twiddle.push_back(float(std::cos(a)));
            m_twiddle.push_back(float(std::sin(a)));
        }
    }
    int bitsN = 0;
    while ((1 << bitsN) < n)
        ++bitsN;
    m_bitrev.resize(size_t(n));
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bitsN; ++b)
            if (i & (1 << b))
                r |= 1 << (bitsN - 1 - b);
        m_bitrev[size_t(i)] = r;
    }
}

// GCC on x86 Linux: also compiled for CPUs with AVX2, chosen when sdrint starts
#if defined(__GNUC__) && !defined(__clang__) && defined(__x86_64__) && defined(__linux__)
__attribute__((target_clones("avx2", "default")))
#endif
void Fft::forward(cf* xc) const
{
    const int n = m_n;
    for (int i = 0; i < n; ++i) {
        const int r = m_bitrev[size_t(i)];
        if (r > i)
            std::swap(xc[i], xc[r]);
    }
    // std::complex<float> is two floats (guaranteed); plain float arithmetic
    // avoids the slow NaN-checking complex multiply and lets the compiler vectorise
    float* x = reinterpret_cast<float*>(xc);
    for (int s = 0; s < n; s += 2) {   // len = 2: the twiddle is 1
        const float ar = x[2 * s], ai = x[2 * s + 1], br = x[2 * s + 2], bi = x[2 * s + 3];
        x[2 * s] = ar + br;
        x[2 * s + 1] = ai + bi;
        x[2 * s + 2] = ar - br;
        x[2 * s + 3] = ai - bi;
    }
    const float* tw = m_twiddle.data();
    for (int len = 4; len <= n; len <<= 1) {
        const int half = len >> 1;
        for (int s = 0; s < n; s += len) {
            float* __restrict a = x + 2 * s;
            float* __restrict b = x + 2 * (s + half);
            for (int k = 0; k < half; ++k) {
                const float wr = tw[2 * k], wi = tw[2 * k + 1];
                const float br = b[2 * k], bi = b[2 * k + 1];
                const float tr = wr * br - wi * bi, ti = wr * bi + wi * br;
                const float ar = a[2 * k], ai = a[2 * k + 1];
                b[2 * k] = ar - tr;
                b[2 * k + 1] = ai - ti;
                a[2 * k] = ar + tr;
                a[2 * k + 1] = ai + ti;
            }
        }
        tw += 2 * half;
    }
}

Fft::~Fft() = default;

std::vector<float> hannWindow(int n)
{
    std::vector<float> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
        w[size_t(i)] = float(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n));
    return w;
}

} // namespace sdrint::dsp
