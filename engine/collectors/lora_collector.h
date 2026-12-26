// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The LoRa tab's receiver: 2 MHz of a LoRa band at once, any setting. The
// samples are searched for LoRa (radio/lora_scan.h) on a thread of its own;
// every channel found gets a decoder, which first goes through the last
// 1.5 s, so the packet that was found is decoded too. A packet is read by
// its sync word: Meshtastic (headers; payloads on the public default key,
// the well-known simple keys and the user's own), MeshCore (node adverts),
// LoRaWAN (device address, counter, port; join requests' EUIs), anything
// else as text or bytes.
#pragma once

#include "collectors/radio_collector.h"
#include "lora/lora_rx.h"
#include "lora/meshtastic_crypto.h"
#include "radio/lora_scan.h"

#include <QHash>
#include <QMutex>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace sdrint {

class LoraCollector : public RadioCollector {
    Q_OBJECT
public:
    static constexpr double kRate = 2.0e6;     // a multiple of every LoRa bandwidth
    static constexpr double kStepHz = 1.8e6;   // what is clean of the 2 MHz: the tab's steps
    static constexpr int kMaxChannels = 8;

    explicit LoraCollector(QObject* parent = nullptr);
    ~LoraCollector() override;

    double centerHz() const override;
    double streamRate() const override { return kRate; }
    // Meshtastic keys to decode with (the user's own and the public default); thread-safe
    void setChannels(const QList<lora::MeshChannelKey>& channels);
    // tests: search on the calling thread, so results come in order
    void setSynchronous(bool on) { m_sync = on; }
    int activeChannels() const { return m_activeChannels.load(); }

signals:
    // a LoRa transmission was found (once each; on the device thread)
    void channelHeard(const sdrint::radio::LoraDetection& d);

protected:
    void configureChain(double rate, double centerHz) override;
    void processBlock(const dsp::cf* x, size_t n) override;

private:
    struct Chan {
        double freqHz = 0, bw = 0;
        int sf = 0;
        dsp::Nco nco;
        dsp::FirDecimator fir;
        std::unique_ptr<lora::LoraReceiver> rx;
        std::vector<dsp::cf> mixed, low;
        quint64 lastSample = 0;   // the sample count when it was last found or decoded
        quint64 lastFound = 0;    // when a search last saw it
        void feed(const dsp::cf* x, size_t n);
    };
    void found(const radio::LoraDetection& d);
    bool addChannel(const radio::LoraDetection& d);   // true: a transmission not seen before
    void onPacket(Chan& c, const lora::LoraPacket& p);
    void scanLoop();
    void handOver();

    double m_center = 0, m_rateNow = kRate;
    quint64 m_count = 0;                     // samples so far (device thread)
    std::vector<dsp::cf> m_hist;             // the last 1.5 s, a ring
    size_t m_histAt = 0;
    bool m_histFull = false;
    std::vector<std::unique_ptr<Chan>> m_chans;
    std::atomic<int> m_activeChannels{0};
    std::vector<dsp::cf> m_scanBuf;

    QMutex m_keyMutex;
    QList<lora::MeshChannelKey> m_keys;
    QHash<quint32, QString> m_names;         // Meshtastic node -> long name
    QHash<QString, qint64> m_recent;         // MeshCore adverts come again through every repeater

    // the search thread
    bool m_sync = false;
    std::mutex m_jobMutex;
    std::condition_variable m_jobCv;
    std::vector<dsp::cf> m_job;
    double m_jobCenter = 0, m_jobRate = 0;
    bool m_jobReady = false, m_quit = false;
    std::vector<radio::LoraDetection> m_found;   // under m_jobMutex: for the device thread
    std::unique_ptr<radio::LoraScanner> m_scanner;
    std::thread m_thread;
};

} // namespace sdrint
