// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "device/sim_backend.h"
#include "sim/sim_world.h"

#include <deque>
#include <memory>
#include <vector>

namespace sdrint::sim {

// Turns the simulated world into RTL-SDR style IQ samples for whatever the
// simulated dongle is tuned to: around 1090 MHz Mode S squitters, anywhere
// else the APRS channel with packets, somebody talking on GMRS 1 now and then, plus a noise floor, steady carriers, a
// drifting signal and the dongle's DC spike, so the waterfall looks real.
class SimGenerator : public device::SampleGenerator {
public:
    SimGenerator(std::shared_ptr<SimWorld> world, int dongleIndex);
    void generate(const device::TuneConfig& cfg, uint8_t* out, size_t pairs, qint64 tMs) override;

    // world-time based generation for tests (no wall clock)
    float noiseSigma = 0.02f;

private:
    void genAprs(const device::TuneConfig& cfg, size_t pairs, qint64 tMs);
    void genAdsb(const device::TuneConfig& cfg, size_t pairs, qint64 tMs);
    void genMeshcore(const device::TuneConfig& cfg, size_t pairs, qint64 tMs);
    void genMesh(const device::TuneConfig& cfg, size_t pairs, qint64 tMs);
    void addCarrier(double freqHz, float amp, double& phase, double fs, size_t n);
    void addTalker(const device::TuneConfig& cfg, size_t pairs, qint64 tMs);

public:
    // Somebody talks on GMRS channel 1 (analog FM) for 3 s every 10 s; on
    // GMRS 4 a radio is keyed for 3 s, 5 s later, with nobody talking.
    static constexpr double kTalkerHz = 462.5625e6, kCarrierHz = 462.6375e6;
    static constexpr qint64 kTalkEveryMs = 10000, kTalkMs = 3000, kCarrierAtMs = 5000;

private:
    double m_talkPhase = 0, m_carrierPhase = 0;

    std::shared_ptr<SimWorld> m_world;
    int m_index;
    Rng m_rng;
    std::vector<float> m_gauss;      // N(0,1) table
    std::vector<cf> m_buf;           // block + Mode S tail
    std::vector<cf> m_carry;         // Mode S frames spilling into the next block
    size_t m_carryLen = 0;
    qint64 m_lastMs = 0;
    double m_lastSec = -1;
    double m_phases[6] = {};
    double m_fmPhase = 0;
    // current APRS transmission
    std::deque<AprsTx> m_queue;
    std::vector<float> m_txAudio;
    size_t m_txPos = 0;
    double m_txOffset = 0;
    float m_txAmp = 0;
    double m_lastRate = 0;
    // current MeshCore packet, pre-rendered
    std::deque<MeshTx> m_mcQueue;
    std::vector<cf> m_mcTx;
    size_t m_mcPos = 0;
    double m_mcPhase = 0;
    qint64 m_mcLastMs = 0;
    // current Meshtastic packet, pre-rendered
    std::deque<MeshTx> m_meshQueue;
    std::vector<cf> m_meshTx;
    size_t m_meshPos = 0;
    double m_meshPhase = 0;
    qint64 m_meshLastMs = 0;
};

} // namespace sdrint::sim
