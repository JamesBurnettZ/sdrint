// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "adsb/adsb_chain.h"
#include "collectors/collector.h"

#include <QElapsedTimer>

namespace sdrint {

class AdsbCollector : public Collector {
    Q_OBJECT
public:
    explicit AdsbCollector(QObject* parent = nullptr);

    QString name() const override { return QStringLiteral("ADS-B"); }
    QString source() const override { return kSourceAdsb; }
    device::TuneConfig tuneConfig() const override;
    double displayCenterHz() const override { return 1090e6; }
    double sampleRate() const override { return 2000000; }
    void setSpectrumOptions(int fftSize, int rowsPerSecond) override;

    void setGain(int tenths) { m_gain = tenths; }
    void setPpm(int ppm) { m_ppm = ppm; }
    // applied at the next start (thread-safe enough: only read in onStreamStart)
    void setHome(std::optional<double> lat, std::optional<double> lon)
    {
        m_homeLat = lat;
        m_homeLon = lon;
    }

    void onStreamStart(const device::TuneConfig& cfg) override;
    void onSamples(const uint8_t* iq, size_t bytes) override;

    // offline input (recorded IQ at 2 MS/s); startMs is the recording's time
    void startOffline(qint64 startMs);
    void processOffline(const uint8_t* iq, size_t bytes) { onSamples(iq, bytes); }

private:
    void updateStats();

    int m_gain = -1;
    int m_ppm = 0;
    std::optional<double> m_homeLat, m_homeLon;
    std::atomic<int> m_fftSize{2048};
    std::atomic<int> m_rows{20};
    adsb::AdsbChain m_chain;
    QElapsedTimer m_statsTimer;
};

} // namespace sdrint
