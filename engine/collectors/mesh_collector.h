// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "collectors/collector.h"
#include "lora/lora_rx.h"
#include "lora/meshtastic.h"
#include "lora/meshtastic_crypto.h"

#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <mutex>

namespace sdrint {

// Meshtastic (LoRa) packet headers on one channel: node ids, destination,
// hops, channel hash, signal strength. Payloads are encrypted and are never
// decrypted; only their size is reported. The hardware is tuned 250 kHz
// above the channel to keep the dongle's DC spike out of it.
class MeshCollector : public Collector {
    Q_OBJECT
public:
    static constexpr double kOffsetHz = 250000;

    explicit MeshCollector(QObject* parent = nullptr);

    QString name() const override { return QStringLiteral("Meshtastic"); }
    QString source() const override { return kSourceMesh; }
    device::TuneConfig tuneConfig() const override;
    double displayCenterHz() const override { return m_freqHz; }
    double sampleRate() const override { return streamRate(); }
    void setSpectrumOptions(int fftSize, int rowsPerSecond) override;

    void setFrequency(double hz) { m_freqHz = hz; }
    void setPreset(const QString& name);   // applied at the next start
    void setGain(int tenths) { m_gain = tenths; }
    void setPpm(int ppm) { m_ppm = ppm; }
    QString preset() const { return m_preset.name; }

    void onStreamStart(const device::TuneConfig& cfg) override;
    void onSamples(const uint8_t* iq, size_t bytes) override;

    // offline replay: samples at sampleRate, channel offsetHz below the centre
    void startOffline(double sampleRate, double offsetHz, qint64 startMs);
    void processComplex(const dsp::cf* x, size_t n);
    quint64 headerlessPackets() const { return m_noHeader; }
    // channel keys to decode with (public default + the user's own); thread-safe
    void setChannels(const QList<lora::MeshChannelKey>& channels);
    quint64 decodedPackets() const { return m_decoded.load(); }

private:
    double streamRate() const { return m_preset.bandwidth > 250000 ? 2000000.0 : 1000000.0; }
    void onPacket(const lora::LoraPacket& p);
    void updateStats();

    double m_freqHz = 906.875e6;
    lora::MeshPreset m_preset{QStringLiteral("LongFast"), 11, 250000, 1};
    int m_gain = -1;
    int m_ppm = 0;
    std::atomic<int> m_fftSize{1024};
    std::atomic<int> m_rows{20};
    lora::LoraReceiver m_rx;
    double m_streamRate = 1e6;
    qint64 m_startMs = 0;
    bool m_offline = false;
    quint64 m_noHeader = 0;
    QMutex m_channelMutex;
    QList<lora::MeshChannelKey> m_channels;
    QHash<quint32, QString> m_names;   // node -> long name (device thread)
    std::atomic<quint64> m_decoded{0};
    QElapsedTimer m_statsTimer;
};

} // namespace sdrint
