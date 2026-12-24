// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The newer receivers:
//   MeshcoreCollector  MeshCore LoRa node adverts
//   IsmCollector       sensors and remotes on 433.92 MHz (rtl_433)
//   UatCollector       aircraft on 978 MHz UAT
//   Vdl2Collector      VDL Mode 2 (ACARS) on 136 MHz, up to 8 channels at once
#pragma once

#include "adsb/vdl2.h"

#include "adsb/aircraft_tracker.h"
#include "adsb/uat.h"

#include "collectors/radio_collector.h"
#include "decode/rtl433.h"
#include "lora/lora_rx.h"
#include "lora/meshcore.h"

#include <QHash>
#include <atomic>
#include <memory>

namespace sdrint {

// MeshCore node adverts (name, type, position). The hardware is tuned
// 250 kHz above the channel to keep the dongle's DC spike out of it.
class MeshcoreCollector : public RadioCollector {
    Q_OBJECT
public:
    static constexpr double kOffsetHz = 250000;
    explicit MeshcoreCollector(QObject* parent = nullptr);
    double centerHz() const override;
    double streamRate() const override { return m_bw.load() > 250000 ? 2000000 : 1000000; }
    void setModem(int sf, double bandwidthHz);   // applied at the next start
    quint64 otherPackets() const { return m_other; }

protected:
    void configureChain(double rate, double centerHz) override;
    void processBlock(const dsp::cf* x, size_t n) override;

private:
    void onPacket(const lora::LoraPacket& p);

    std::atomic<int> m_sf{7};
    std::atomic<double> m_bw{62500};
    double m_freqHz = 910.525e6;
    lora::LoraReceiver m_rx;
    quint64 m_other = 0;
    QHash<QString, qint64> m_recent;
};

// Weather stations, sensors and remotes (rtl_433's decoders), the receiver of
// the Data tab's 433 MHz row: a receiver like the others, so it takes turns
// on a dongle with them. Tuned 300 kHz above the channel (the DC spike), and
// brought down to the 256 kS/s rtl_433 works at.
class IsmCollector : public RadioCollector {
    Q_OBJECT
public:
    static constexpr double kOffsetHz = 300000;
    static constexpr double kRate = 1024000;
    static constexpr double kDecodeRate = 256000;
    explicit IsmCollector(QObject* parent = nullptr);
    double centerHz() const override;
    double streamRate() const override { return kRate; }

protected:
    void configureChain(double rate, double centerHz) override;
    void processBlock(const dsp::cf* x, size_t n) override;

private:
    void onReport(const QString& model, const QString& text);

    double m_freqHz = 433.92e6;
    dsp::Nco m_nco;
    dsp::FirDecimator m_decim;
    std::vector<dsp::cf> m_mixed, m_low;
    std::unique_ptr<decode::Rtl433> m_rtl;
    QHash<QString, qint64> m_recent;
};

// UAT on 978 MHz: aircraft (and the traffic the ground stations send) go to
// the map as aircraft, like ADS-B on 1090 MHz; ground station uplinks are
// counted. Tuned on the channel at 2.083334 MS/s, two samples a bit.
class UatCollector : public RadioCollector {
    Q_OBJECT
public:
    explicit UatCollector(QObject* parent = nullptr);
    double centerHz() const override;
    double streamRate() const override { return adsb::kUatRate; }
    quint64 uplinks() const { return m_uplinks; }

protected:
    void configureChain(double rate, double centerHz) override;
    void processBlock(const dsp::cf* x, size_t n) override;

private:
    adsb::UatDemod m_demod;
    adsb::AircraftTracker m_tracker;
    qint64 m_lastExpire = 0;
    quint64 m_uplinks = 0;
};

// VDL Mode 2: the ACARS messages of airliners and the ground, stored with
// the aircraft (by its ICAO address); the other frames are counted. One
// stream at 1.05 MS/s covers the channels (within 800 kHz), each brought down
// to 105 kS/s and demodulated on its own.
class Vdl2Collector : public RadioCollector {
    Q_OBJECT
public:
    static constexpr double kRate = 1050000;
    explicit Vdl2Collector(QObject* parent = nullptr);
    double centerHz() const override;
    double streamRate() const override { return kRate; }
    static double centerFor(const QList<double>& channels);   // away from the dongle's DC spike

protected:
    void configureChain(double rate, double centerHz) override;
    void processBlock(const dsp::cf* x, size_t n) override;

private:
    struct Channel {
        double hz = 0;
        dsp::Nco nco;
        dsp::FirDecimator first, second;   // by 5, then by 2
        adsb::Vdl2Demod demod;
        std::vector<dsp::cf> mixed, mid, low;
    };
    void onFrame(const Channel& ch, const adsb::Vdl2Frame& f);

    std::vector<std::unique_ptr<Channel>> m_channels;
    QHash<QString, qint64> m_recent;
};

} // namespace sdrint
