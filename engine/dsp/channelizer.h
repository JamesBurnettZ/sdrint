// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Fast-convolution (overlap-save) channelizer: one FFT per block of the wide
// input serves any number of narrow channels. A channel takes the FFT bins
// around its frequency, multiplies them by the low-pass response and runs a
// small inverse FFT, which yields its samples already mixed to baseband and
// decimated. Watching 20 channels costs one big FFT plus 20 tiny ones per
// block, instead of 20 mixers and filters running at the full sample rate.
#pragma once

#include "dsp/fft.h"
#include "dsp/primitives.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace sdrint::dsp {

class OlsChannelizer {
public:
    // fftSize: power of two; filterTaps: odd, the channel filters' length.
    // Each block adds hop() = fftSize - filterTaps + 1 new input samples.
    void configure(double sampleRate, int fftSize = 4096, int filterTaps = 1025);
    void reset();

    double sampleRate() const { return m_rate; }
    int fftSize() const { return m_n; }
    int filterTaps() const { return m_taps; }
    int hop() const { return m_n - m_taps + 1; }
    double binHz() const { return m_rate / m_n; }

    // Adds samples; after every complete block, blockDone() runs with the
    // block's spectrum available through spectrum() and its samples through
    // block() (fftSize() samples, oldest first).
    template <class F>
    void push(const cf* x, size_t n, F&& blockDone)
    {
        while (n > 0) {
            const size_t take = std::min(n, size_t(m_n - m_fill));
            std::copy(x, x + take, m_buf.begin() + m_fill);
            m_fill += int(take);
            x += take;
            n -= take;
            if (m_fill == m_n) {
                std::copy(m_buf.begin(), m_buf.end(), m_spec.begin());
                m_fft->forward(m_spec.data());
                blockDone();
                ++m_blocks;
                // keep the last filterTaps-1 samples as the next block's history
                std::copy(m_buf.end() - (m_taps - 1), m_buf.end(), m_buf.begin());
                m_fill = m_taps - 1;
            }
        }
    }

    const std::vector<cf>& spectrum() const { return m_spec; }
    const std::vector<cf>& block() const { return m_buf; }
    unsigned long long blocks() const { return m_blocks; }

private:
    double m_rate = 2048000;
    int m_n = 0;
    int m_taps = 0;
    int m_fill = 0;
    unsigned long long m_blocks = 0;
    std::unique_ptr<Fft> m_fft;
    std::vector<cf> m_buf, m_spec;
};

// One channel of an OlsChannelizer.
class OlsChannel {
public:
    // offsetHz: channel frequency relative to the input's centre. cutoffHz:
    // one-sided pass band. decimation must divide fftSize, filterTaps-1 and
    // hop() of the channelizer. Returns false if it does not.
    bool configure(const OlsChannelizer& c, double offsetHz, double cutoffHz, int decimation);
    double outputRate() const { return m_outRate; }
    int samplesPerBlock() const { return m_valid; }
    // After a channelizer block: writes samplesPerBlock() baseband samples.
    void extract(const OlsChannelizer& c, cf* out);

private:
    int m_n = 0, m_m = 0, m_d = 1, m_kc = 0, m_skip = 0, m_valid = 0;
    double m_outRate = 0;
    std::vector<cf> m_resp;   // filter response, bins -M/2..M/2-1 (wrapped)
    std::vector<cf> m_work;
    std::unique_ptr<Fft> m_ifft;
    cf m_rot{1, 0}, m_rotStep{1, 0};
    Nco m_residual;           // the part of the offset below one bin
    int m_blocksSinceNorm = 0;
};

} // namespace sdrint::dsp
