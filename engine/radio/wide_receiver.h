// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Everything sdrint does with one dongle's 2 MHz of spectrum, on the dongle's
// thread. One FFT per block of samples (overlap-save) serves all of it:
//  - any number of channels at once, each with its own squelch, audio and
//    samples for its decoder;
//  - the spectrum display and the noise floor (a Hann window applied to the
//    same FFT's bins, so no second FFT is needed);
//  - or a sweep: the dongle steps through a list of centre frequencies and
//    every step's averaged spectrum is reported.
// Switching between channels and a sweep only retunes; the stream goes on.
#pragma once

#include "decode/decoder.h"
#include "device/device_arbiter.h"
#include "dsp/channelizer.h"
#include "dsp/spectrum_tap.h"
#include "radio/lora_scan.h"
#include "radio/plan.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QVector>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace sdrint::radio {

struct Vfo {
    quint64 id = 0;
    double freqHz = 0;
    Mode mode = Mode::Nfm;
    bool squelch = true;
    double squelchDb = 6;   // opens this far above the noise floor (noise alone reads about 1.6 dB)
    bool audio = true;      // demodulate
    bool tap = true;        // samples for a decoder
    bool operator==(const Vfo& o) const
    {
        return id == o.id && freqHz == o.freqHz && mode == o.mode && squelch == o.squelch && squelchDb == o.squelchDb
               && audio == o.audio && tap == o.tap;
    }
};

struct VfoState {
    float snrDb = -99;
    bool open = false;
    qint64 lastOpenMs = 0;   // wall clock
    int hits = 0;            // times the squelch opened
};

struct SweepPlan {
    QList<double> centersHz;
    int dwellMs = 50;
    quint64 serial = 0;
};

// One step of a sweep: power per bin, lowest frequency first.
struct SweepChunk {
    quint64 serial = 0;
    int step = 0, steps = 0;
    double centerHz = 0;
    double binHz = 500;
    QVector<float> db;
};

class WideReceiver : public QObject, public device::SampleSink {
    Q_OBJECT
public:
    static constexpr int kAudioRate = 32000;
    static constexpr double kStepHz = 1.5e6;   // between the centres of a sweep

    explicit WideReceiver(const QString& spectrumName, QObject* parent = nullptr);
    ~WideReceiver() override;

    void setSpectrumBus(dsp::SpectrumBus* bus) { m_bus = bus; }
    void setRowsPerSecond(int n) { m_rowsPerSecond.store(n); }
    // Any thread; taken over at the next block of samples.
    void setChannels(const QList<Vfo>& vfos, double centerHz);
    void setSweep(const SweepPlan& plan);
    // While sweeping, look for LoRa in the steps that reach a LoRa band
    // (on a thread of its own; a step that comes while it is busy is skipped).
    void setLoraScan(bool on) { m_loraOn.store(on); }
    QHash<quint64, VfoState> states() const;
    double centerHz() const { return m_pubCenter.load(); }
    bool streaming() const { return m_streaming.load(); }
    quint64 blocks() const { return m_pubBlocks.load(); }

    // SampleSink, on the device thread
    void attachRetuner(std::function<bool(uint32_t)> fn) override;
    void onStreamStart(const device::TuneConfig& cfg) override;
    void onSamples(const uint8_t* iq, size_t bytes) override;
    void onStreamStop() override;
    void processComplex(dsp::cf* x, size_t n);   // x is changed (DC removal)

signals:   // emitted on the device thread
    void audio(quint64 vfo, const QByteArray& pcm);   // 16-bit mono at kAudioRate, while the squelch is open
    void tapped(quint64 vfo, const sdrint::decode::TapPtr& block);
    void swept(const sdrint::radio::SweepChunk& chunk);
    void loraFound(quint64 serial, const sdrint::radio::LoraDetection& d);   // on the LoRa thread

private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void highpass(double fc, double fs, double q);
        float step(float x)
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    struct Chan {
        Vfo v;
        VfoState st;
        dsp::OlsChannel ach, narrow, wide;
        dsp::FmDiscriminator disc;
        dsp::FirReal lp;
        Biquad hp1, hp2;
        float deemph = 0, amLevel = 0;
        int decimPhase = 0;
        bool tapWide = false;
        std::vector<int16_t> pcm;
        std::shared_ptr<decode::TapBlock> tapBlock;
        std::deque<decode::TapPtr> preroll;   // from just before a signal came up
        double gateUntil = 0;
    };

    void applyControl();
    void tune(double hz);
    void configure(Chan& c);
    void onBlock();
    void decide();
    void demodulate(Chan& c);
    void tap(Chan& c);
    void flushAudio(Chan& c);
    void emitRow();
    void sweepStep();
    void publish();
    void retuneLoop();
    void clearPower();
    void loraLoop();

    const QString m_name;
    std::atomic<int> m_rowsPerSecond{20};

    mutable QMutex m_ctl;
    QList<Vfo> m_reqVfos;
    double m_reqCenter = 0;
    SweepPlan m_reqSweep;
    quint64 m_reqSerial = 0;

    // Retuning happens on a helper thread: the device thread runs libusb's
    // event handling, which the retune's control transfers need.
    std::mutex m_rtReqMutex, m_rtFnMutex;
    std::condition_variable m_rtCv;
    std::function<bool(uint32_t)> m_retuner;
    uint32_t m_rtReqHz = 0;
    quint64 m_rtReqGen = 0;
    std::atomic<quint64> m_rtDoneGen{0};
    bool m_rtQuit = false;
    std::thread m_rtThread;

    QPointer<dsp::SpectrumBus> m_bus;

    // device thread
    quint64 m_serial = 0;
    std::vector<std::unique_ptr<Chan>> m_chans;
    SweepPlan m_sweep;
    int m_step = 0;
    double m_stepEnd = 0;
    double m_rate = kSampleRate, m_center = 0, m_wantCenter = 0;
    quint64 m_wantGen = 0;
    bool m_tuning = false;
    size_t m_settle = 0;
    double m_ms = 0, m_nextDecision = 0, m_nextRow = 0;
    float m_dcI = 0, m_dcQ = 0;
    dsp::U8ToComplex m_u8;
    std::vector<dsp::cf> m_buf, m_abuf;
    std::vector<float> m_dbuf, m_pAcc, m_rowAcc, m_tmp;
    dsp::OlsChannelizer m_ch;
    int m_pCount = 0, m_rowCount = 0;
    unsigned long long m_blocks = 0;

    mutable QMutex m_snapMutex;
    QHash<quint64, VfoState> m_snap;
    std::atomic<double> m_pubCenter{0};
    std::atomic<bool> m_streaming{false};
    std::atomic<quint64> m_pubBlocks{0};

    // LoRa search: the device thread fills m_loraBuf during a step, and the
    // LoRa thread scans what it is handed
    std::atomic<bool> m_loraOn{false};
    std::vector<dsp::cf> m_loraBuf;            // device thread
    size_t m_loraSkip = 0;
    std::mutex m_loraMutex;
    std::condition_variable m_loraCv;
    std::vector<dsp::cf> m_loraJob;            // under m_loraMutex
    double m_loraJobCenter = 0, m_loraJobRate = 0;
    quint64 m_loraJobSerial = 0;
    bool m_loraJobReady = false, m_loraQuit = false;
    std::thread m_loraThread;
};

} // namespace sdrint::radio

Q_DECLARE_METATYPE(sdrint::radio::SweepChunk)
Q_DECLARE_METATYPE(sdrint::radio::LoraDetection)
