// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Base of the newer receivers (MeshCore): tuning,
// gain, spectrum tap, signal level and offline input are handled here; a
// subclass sets up its decoder in configureChain() and gets complex samples
// in processBlock().
#pragma once

#include "collectors/collector.h"
#include "dsp/primitives.h"
#include "dsp/spectrum_tap.h"

#include <QElapsedTimer>
#include <QList>
#include <QMutex>

namespace sdrint {

class RadioCollector : public Collector {
    Q_OBJECT
public:
    RadioCollector(QString source, QString name, QObject* parent = nullptr);

    QString name() const override { return m_name; }
    QString source() const override { return m_source; }
    device::TuneConfig tuneConfig() const override;
    double displayCenterHz() const override;
    double sampleRate() const override { return streamRate(); }
    void setSpectrumOptions(int fftSize, int rowsPerSecond) override;

    // applied at the next start
    void setFrequencies(const QList<double>& hz);
    QList<double> frequencies() const;
    void setGain(int tenths) { m_gain = tenths; }
    void setPpm(int ppm) { m_ppm = ppm; }

    void onStreamStart(const device::TuneConfig& cfg) override;
    void onSamples(const uint8_t* iq, size_t bytes) override;

    // Offline input (tests, recordings): complex samples at `rate` centred on
    // centerHz; events are stamped from startMs on.
    void startOffline(double rate, double centerHz, qint64 startMs);
    void processComplex(const dsp::cf* x, size_t n);

    // The hardware centre and rate for the current frequencies.
    virtual double centerHz() const = 0;
    virtual double streamRate() const = 0;

protected:
    // device thread: (re)build the decoder for this rate and centre
    virtual void configureChain(double rate, double centerHz) = 0;
    virtual void processBlock(const dsp::cf* x, size_t n) = 0;

    // Time of the sample being processed (wall clock live, sample clock offline).
    qint64 sampleTimeMs() const;
    void emitEvent(const Event& e, bool count = true);   // counts it as a valid packet
    void noteDetected(quint64 n = 1) { m_detected.fetch_add(n); }
    void noteBad(quint64 n = 1) { m_badCrc.fetch_add(n); }
    void noteValid(quint64 n = 1) { m_valid.fetch_add(n); }   // a good packet that is not stored
    QList<double> m_freqs;            // copy taken at stream start (device thread)

private:
    void process(const dsp::cf* x, size_t n);

    QString m_source, m_name;
    mutable QMutex m_freqMutex;
    QList<double> m_wanted;
    int m_gain = -1;
    int m_ppm = 0;
    dsp::U8ToComplex m_u8;
    dsp::SpectrumTap m_tap;
    std::vector<dsp::cf> m_buf;
    double m_rateNow = 0;
    bool m_offline = false;
    qint64 m_startMs = 0;
    quint64 m_samples = 0;
    double m_powerAcc = 0;
    quint64 m_powerCount = 0;
    QElapsedTimer m_statsTimer;
};

} // namespace sdrint
