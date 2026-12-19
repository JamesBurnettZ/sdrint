// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "dsp/spectrum_tap.h"

#include <QDateTime>
#include <cmath>

namespace sdrint::dsp {

double binFrequency(double centerHz, double sampleRateHz, int fftSize, int bin)
{
    return centerHz + (bin - fftSize / 2) * (sampleRateHz / fftSize);
}

double frequencyToBin(double centerHz, double sampleRateHz, int fftSize, double freqHz)
{
    return fftSize / 2 + (freqHz - centerHz) / (sampleRateHz / fftSize);
}

SpectrumTap::SpectrumTap()
{
    for (int i = 0; i < 256; ++i)
        m_u8lut[i] = (float(i) - 127.5f) / 127.5f;
    applySettings();
}

void SpectrumTap::pushU8(const uint8_t* iq, size_t pairs)
{
    if (!m_enabled.load(std::memory_order_relaxed) || !m_sink)
        return;
    while (pairs > 0) {
        const double samplesPerRow = m_rate / m_rows;
        size_t n;
        if (m_fftsInRow < m_maxFfts) {
            n = std::min(pairs, size_t(m_n - m_fill));
            if (m_conv.size() < n)
                m_conv.resize(size_t(m_n));
            for (size_t i = 0; i < n; ++i)
                m_conv[i] = cf(m_u8lut[iq[2 * i]], m_u8lut[iq[2 * i + 1]]);
        } else {
            n = std::min(pairs, size_t(std::max(1.0, samplesPerRow - m_samplesInRow)));
            if (m_conv.empty())
                m_conv.resize(size_t(m_n));
        }
        push(m_conv.data(), n);   // in skip mode the data is not read
        iq += 2 * n;
        pairs -= n;
    }
}

void SpectrumTap::setSampleRate(double hz)
{
    m_rate = hz;
}

void SpectrumTap::setCenter(double centerHz, double dcOffsetHz, bool showDc)
{
    m_centerHz.store(centerHz);
    m_dcOffsetHz.store(dcOffsetHz);
    m_showDc.store(showDc);
}

void SpectrumTap::applySettings()
{
    int n = m_reqFftSize.load();
    if (!Fft::isPowerOfTwo(n) || n < 64 || n > 16384)
        n = 1024;
    m_rows = std::max(1, std::min(100, m_reqRows.load()));
    if (n != m_n) {
        m_n = n;
        m_fft = std::make_unique<Fft>(n);
        m_window = hannWindow(n);
        double s = 0;
        for (float w : m_window)
            s += w;
        m_windowNorm = float(1.0 / (s * s));
        m_in.assign(size_t(n), cf());
        m_work.assign(size_t(n), cf());
        m_acc.assign(size_t(n), 0.f);
        m_tmp.assign(size_t(n), 0.f);
        m_fill = 0;
        m_fftsInRow = 0;
        m_samplesInRow = 0;
    }
}

void SpectrumTap::push(const cf* x, size_t count)
{
    if (!m_enabled.load(std::memory_order_relaxed) || !m_sink)
        return;
    const double samplesPerRow = m_rate / m_rows;
    size_t i = 0;
    while (i < count) {
        if (m_fftsInRow < m_maxFfts) {
            const size_t take = std::min(count - i, size_t(m_n - m_fill));
            std::copy(x + i, x + i + take, m_in.begin() + m_fill);
            m_fill += int(take);
            i += take;
            m_samplesInRow += double(take);
            if (m_fill == m_n) {
                for (int k = 0; k < m_n; ++k)
                    m_work[size_t(k)] = m_in[size_t(k)] * m_window[size_t(k)];
                m_fft->forward(m_work.data());
                for (int k = 0; k < m_n; ++k)
                    m_acc[size_t(k)] += std::norm(m_work[size_t(k)]);
                ++m_fftsInRow;
                m_fill = 0;
            }
        } else {
            // budget for this row used: skip samples until the row is due
            const size_t skip = std::min(count - i, size_t(std::max(1.0, samplesPerRow - m_samplesInRow)));
            i += skip;
            m_samplesInRow += double(skip);
        }
        if (m_samplesInRow >= samplesPerRow) {
            if (m_fftsInRow > 0)
                emitRow();
            m_fftsInRow = 0;
            m_fill = 0;
            m_samplesInRow = 0;
            std::fill(m_acc.begin(), m_acc.end(), 0.f);
            if (m_reqFftSize.load(std::memory_order_relaxed) != m_n || m_reqRows.load(std::memory_order_relaxed) != m_rows) {
                applySettings();
                return push(x + i, count - i);
            }
        }
    }
}

void SpectrumTap::emitRow()
{
    SpectrumRow row;
    row.source = m_source;
    row.sampleRateHz = m_rate;
    row.centerHz = m_centerHz.load();
    row.dcOffsetHz = m_dcOffsetHz.load();
    row.hasDcSpike = m_showDc.load();
    row.tsMs = QDateTime::currentMSecsSinceEpoch();
    row.fftsAveraged = m_fftsInRow;
    const int n = m_n;
    const float scale = m_windowNorm / float(m_fftsInRow);
    // fft shift + dB
    for (int k = 0; k < n; ++k) {
        const int src = (k + n / 2) % n;
        m_tmp[size_t(k)] = 10.f * std::log10(m_acc[size_t(src)] * scale + 1e-20f);
    }
    // light smoothing across neighbouring bins
    row.db.resize(n);
    float* out = row.db.data();
    out[0] = m_tmp[0];
    out[n - 1] = m_tmp[size_t(n - 1)];
    for (int k = 1; k < n - 1; ++k)
        out[k] = m_smooth ? 0.15f * m_tmp[size_t(k - 1)] + 0.7f * m_tmp[size_t(k)] + 0.15f * m_tmp[size_t(k + 1)]
                         : m_tmp[size_t(k)];
    ++m_rowsEmitted;
    m_sink(std::move(row));
}

// ---------------------------------------------------------------- SpectrumBus

SpectrumBus::SpectrumBus(QObject* parent) : QObject(parent)
{
    qRegisterMetaType<SpectrumRow>();
}

void SpectrumBus::offer(SpectrumRow&& row)
{
    if (!m_mutex.tryLock()) {
        m_dropped.fetch_add(1);
        return;
    }
    bool replaced = false;
    for (SpectrumRow& s : m_slots) {
        if (s.source == row.source) {
            s = std::move(row);
            replaced = true;
            break;
        }
    }
    if (replaced)
        m_dropped.fetch_add(1);
    else
        m_slots.append(std::move(row));
    const bool needPost = !m_posted;
    m_posted = true;
    m_mutex.unlock();
    if (needPost)
        QMetaObject::invokeMethod(this, [this] { deliver(); }, Qt::QueuedConnection);
}

void SpectrumBus::deliver()
{
    QList<SpectrumRow> rows;
    {
        QMutexLocker lock(&m_mutex);
        rows.swap(m_slots);
        m_posted = false;
    }
    for (const SpectrumRow& r : rows)
        emit rowReady(r);
}

} // namespace sdrint::dsp
