// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "aprs/aprs_chain.h"
#include "collectors/collector.h"

#include <QElapsedTimer>
#include <QMutex>

namespace sdrint {

class AprsCollector : public Collector {
    Q_OBJECT
public:
    explicit AprsCollector(QObject* parent = nullptr);
    // Another APRS receiver under its own source (the ISS digipeater).
    AprsCollector(QString source, QString name, double freqHz, QObject* parent = nullptr);

    QString name() const override { return m_name; }
    QString source() const override { return m_source; }
    device::TuneConfig tuneConfig() const override;
    double displayCenterHz() const override { return m_freqHz; }
    double sampleRate() const override { return 240000; }
    void setSpectrumOptions(int fftSize, int rowsPerSecond) override;

    // applied at the next start
    void setFrequency(double hz) { m_freqHz = hz; }
    void setOffset(double hz) { m_offsetHz = hz; }
    void setGain(int tenths) { m_gain = tenths; }
    void setPpm(int ppm) { m_ppm = ppm; }

    // SampleSink (device thread)
    void onStreamStart(const device::TuneConfig& cfg) override;
    void onSamples(const uint8_t* iq, size_t bytes) override;

    // Offline inputs (any thread, not while streaming from a device)
    void startOffline(double inputRate);
    void processComplexOffline(const dsp::cf* x, size_t n);
    void startAudio(double audioRate);
    void processAudio(const float* audio, size_t n);
    // Clock for offline input: events are stamped with this time.
    void setOfflineClock(qint64 startMs, double rate) { m_offlineStart = startMs; m_offlineRate = rate; }

private:
    void handleFrame(const aprs::Ax25Frame& f);
    void updateStats(bool force = false);
    qint64 eventTime() const;

    QString m_source = kSourceAprs;
    QString m_name = QStringLiteral("APRS");
    double m_freqHz = 144.39e6;
    double m_offsetHz = 100000;
    int m_gain = -1;
    int m_ppm = 0;
    std::atomic<int> m_fftSize{1024};
    std::atomic<int> m_rows{20};
    aprs::AprsChain m_chain;
    QElapsedTimer m_statsTimer;
    qint64 m_offlineStart = 0;
    double m_offlineRate = 0;
    quint64 m_offlineSamples = 0;
};

} // namespace sdrint
