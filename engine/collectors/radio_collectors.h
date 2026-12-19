// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The newer receivers:
//   MeshcoreCollector  MeshCore LoRa node adverts
#pragma once

#include "collectors/radio_collector.h"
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

} // namespace sdrint
