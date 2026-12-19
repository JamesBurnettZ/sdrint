// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "dsp/fft.h"

#include <QMetaType>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVector>
#include <atomic>
#include <functional>
#include <memory>

namespace sdrint::dsp {

// One averaged power spectrum, fft-shifted (bin 0 = lowest frequency,
// bin N/2 = center frequency), in dB relative to full scale.
struct SpectrumRow {
    QString source;          // "aprs" / "adsb"
    QVector<float> db;
    double centerHz = 0;     // frequency at bin N/2
    double sampleRateHz = 0; // span of the row
    double dcOffsetHz = 0;   // where the dongle's DC spike sits relative to center
    bool hasDcSpike = false;
    qint64 tsMs = 0;
    int fftsAveraged = 0;

    int size() const { return int(db.size()); }
    double binHz() const { return db.isEmpty() ? 0 : sampleRateHz / db.size(); }
    double binFrequency(int bin) const { return centerHz + (bin - size() / 2) * binHz(); }
    double binOf(double freqHz) const { return size() / 2 + (freqHz - centerHz) / binHz(); }
};

// Frequency mapping helpers (also used by the waterfall axis).
double binFrequency(double centerHz, double sampleRateHz, int fftSize, int bin);
double frequencyToBin(double centerHz, double sampleRateHz, int fftSize, double freqHz);

// Produces averaged power spectra from a complex sample stream. Called from
// the receive chain's thread; it computes at most maxFftsPerRow FFTs per
// output row and skips the remaining samples, so its cost stays a small
// fixed fraction of the real-time budget. Settings may be changed from any
// thread; they take effect at the next row.
class SpectrumTap {
public:
    using Sink = std::function<void(SpectrumRow&&)>;

    SpectrumTap();
    void setSource(const QString& s) { m_source = s; }
    void setSampleRate(double hz);
    void setCenter(double centerHz, double dcOffsetHz, bool showDc);
    void setFftSize(int n) { m_reqFftSize.store(n); }
    void setRowsPerSecond(int r) { m_reqRows.store(r); }
    void setMaxFftsPerRow(int n) { m_maxFfts = n; }
    void setEnabled(bool e) { m_enabled.store(e); }
    void setSmoothing(bool on) { m_smooth = on; }
    void setSink(Sink s) { m_sink = std::move(s); }
    int fftSize() const { return m_n; }
    int rowsPerSecond() const { return m_rows; }

    void push(const cf* x, size_t n);
    // Raw RTL-SDR bytes; converts only the samples the tap actually uses.
    void pushU8(const uint8_t* iq, size_t pairs);
    quint64 rowsEmitted() const { return m_rowsEmitted; }

private:
    void applySettings();
    void emitRow();

    QString m_source;
    std::atomic<int> m_reqFftSize{1024};
    std::atomic<int> m_reqRows{20};
    std::atomic<bool> m_enabled{true};
    std::atomic<double> m_centerHz{0};
    std::atomic<double> m_dcOffsetHz{0};
    std::atomic<bool> m_showDc{false};
    double m_rate = 240000;
    int m_n = 0;
    int m_rows = 20;
    int m_maxFfts = 8;
    bool m_smooth = true;
    std::unique_ptr<Fft> m_fft;
    std::vector<float> m_window;
    float m_windowNorm = 1;   // 1 / (sum of window)^2
    std::vector<cf> m_in;     // collected samples
    std::vector<cf> m_work;
    std::vector<float> m_acc; // accumulated power
    std::vector<float> m_tmp;
    std::vector<cf> m_conv;
    float m_u8lut[256];
    int m_fill = 0;
    int m_fftsInRow = 0;
    double m_samplesInRow = 0;
    quint64 m_rowsEmitted = 0;
    Sink m_sink;
};

// Hands spectrum rows from receive threads to the UI thread without ever
// blocking the receive thread: a single-slot mailbox per source; if the UI
// has not taken the previous row yet it is replaced (rows are dropped, never
// decoder samples). rowReady is emitted on the bus's (UI) thread.
class SpectrumBus : public QObject {
    Q_OBJECT
public:
    explicit SpectrumBus(QObject* parent = nullptr);
    void offer(SpectrumRow&& row);   // any thread
    quint64 dropped() const { return m_dropped.load(); }

signals:
    void rowReady(const sdrint::dsp::SpectrumRow& row);

private:
    void deliver();
    QMutex m_mutex;
    QList<SpectrumRow> m_slots;
    bool m_posted = false;
    std::atomic<quint64> m_dropped{0};
};

} // namespace sdrint::dsp

Q_DECLARE_METATYPE(sdrint::dsp::SpectrumRow)
