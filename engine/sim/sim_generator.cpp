// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "sim/sim_generator.h"

#include "lora/meshcore.h"

#include "lora/lora_codec.h"
#include "lora/meshtastic.h"

#include <cmath>

namespace sdrint::sim {

SimGenerator::SimGenerator(std::shared_ptr<SimWorld> world, int dongleIndex)
    : m_world(std::move(world)), m_index(dongleIndex), m_rng(0xC0FFEEULL + uint64_t(dongleIndex) * 7919)
{
    m_gauss.resize(1 << 16);
    for (float& g : m_gauss)
        g = m_rng.gauss();
}

void SimGenerator::addCarrier(double freqHz, float amp, double& phase, double fs, size_t n)
{
    if (std::fabs(freqHz) >= fs / 2)
        return;
    const double w = 2 * M_PI * freqHz / fs;
    cf p(float(std::cos(phase)), float(std::sin(phase)));
    const cf step(float(std::cos(w)), float(std::sin(w)));
    for (size_t i = 0; i < n; ++i) {
        m_buf[i] += amp * p;
        p *= step;
    }
    phase = std::fmod(phase + w * double(n), 2 * M_PI);
}

void SimGenerator::generate(const device::TuneConfig& cfg, uint8_t* out, size_t pairs, qint64 tMs)
{
    if (m_buf.size() < pairs + 512)
        m_buf.assign(pairs + 512, cf());
    // noise floor (table-based Gaussian noise keeps this cheap at 2 MS/s)
    const float sigma = noiseSigma;
    const float* g = m_gauss.data();
    for (size_t i = 0; i < pairs; ++i) {
        const uint64_t r = m_rng.next();
        m_buf[i] = cf(sigma * g[r & 0xFFFF], sigma * g[(r >> 16) & 0xFFFF]);
    }
    if (std::fabs(double(cfg.centerHz) - m_world->meshFrequency()) < 1e6)
        genMesh(cfg, pairs, tMs);
    else if (std::fabs(double(cfg.centerHz) - m_world->meshcoreFrequency()) < 1e6)
        genMeshcore(cfg, pairs, tMs);
    else if (std::fabs(double(cfg.centerHz) - 1090e6) < 5e6)
        genAdsb(cfg, pairs, tMs);
    else
        genAprs(cfg, pairs, tMs);
    addTalker(cfg, pairs, tMs);
    // the dongle's DC spike
    const cf dc(0.012f, 0.008f);
    for (size_t i = 0; i < pairs; ++i)
        m_buf[i] += dc;
    toU8(m_buf.data(), pairs, out);
}

void SimGenerator::addTalker(const device::TuneConfig& cfg, size_t pairs, qint64 tMs)
{
    const double fs = cfg.sampleRate;
    if (fs <= 0)
        return;
    const double rel = kTalkerHz - double(cfg.centerHz), relCarrier = kCarrierHz - double(cfg.centerHz);
    const bool talker = std::fabs(rel) <= 0.45 * fs, carrier = std::fabs(relCarrier) <= 0.45 * fs;
    if (!talker && !carrier)
        return;
    double audio = 0;
    for (size_t i = 0; i < pairs; ++i) {
        const double tm = double(tMs) + double(i) * 1000.0 / fs;
        const double inCycle = std::fmod(tm, double(kTalkEveryMs));
        if (talker && inCycle < double(kTalkMs)) {
            if (i % 32 == 0) {
                // a voice: two tones in syllables of about 1/4 s, silent
                // between them, and a pause between "words"
                const double s = tm / 1000.0;
                const double syl = std::max(0.0, std::sin(2 * M_PI * 4 * s));
                const double word = std::fmod(s, 1.0) < 0.75 ? 1.0 : 0.0;
                audio = (0.6 * std::sin(2 * M_PI * 400 * s) + 0.4 * std::sin(2 * M_PI * 900 * s)) * syl * word;
            }
            m_talkPhase += 2 * M_PI * (rel + 2500 * audio) / fs;
            if (m_talkPhase > 2 * M_PI)
                m_talkPhase -= 2 * M_PI * std::floor(m_talkPhase / (2 * M_PI));
            m_buf[i] += cf(0.25f * float(std::cos(m_talkPhase)), 0.25f * float(std::sin(m_talkPhase)));
        }
        if (carrier && inCycle >= double(kCarrierAtMs) && inCycle < double(kCarrierAtMs + kTalkMs)) {   // keyed, silent
            m_carrierPhase += 2 * M_PI * relCarrier / fs;
            if (m_carrierPhase > 2 * M_PI)
                m_carrierPhase -= 2 * M_PI * std::floor(m_carrierPhase / (2 * M_PI));
            m_buf[i] += cf(0.25f * float(std::cos(m_carrierPhase)), 0.25f * float(std::sin(m_carrierPhase)));
        }
    }
}

void SimGenerator::genAprs(const device::TuneConfig& cfg, size_t pairs, qint64 tMs)
{
    const double fs = cfg.sampleRate;
    const double target = m_world->aprsFrequency();
    const double rel = target - double(cfg.centerHz);   // where the monitored channel sits
    if (fs != m_lastRate) {
        m_lastRate = fs;
        m_queue.clear();
        m_txAudio.clear();
        m_txPos = 0;
    }
    // steady narrow carriers, a slowly drifting signal
    addCarrier(rel - 70000, 0.020f, m_phases[0], fs, pairs);
    addCarrier(rel + 42500, 0.010f, m_phases[1], fs, pairs);
    addCarrier(rel - 27500, 0.006f, m_phases[2], fs, pairs);
    const double drift = rel - 60000 + 45000 * std::sin(double(tMs % 120000) / 120000.0 * 2 * M_PI);
    addCarrier(drift, 0.012f, m_phases[3], fs, pairs);

    // APRS packets at the monitored frequency
    const qint64 blockMs = qint64(1000.0 * double(pairs) / fs);
    if (m_lastMs == 0 || tMs - m_lastMs > 5000)
        m_lastMs = tMs;
    for (const AprsTx& tx : m_world->aprsTransmissions(m_lastMs, tMs + blockMs))
        m_queue.push_back(tx);
    m_lastMs = tMs + blockMs;

    size_t i = 0;
    while (i < pairs) {
        if (m_txPos >= m_txAudio.size()) {
            if (m_queue.empty())
                break;
            const AprsTx tx = m_queue.front();
            m_queue.pop_front();
            m_txAudio = aprsFrameAudio(tx.frame, fs, 0.9);
            m_txPos = 0;
            m_txOffset = rel + tx.freqErrorHz;
            m_txAmp = tx.amplitude;
            // start at the scheduled time within this block
            const qint64 startIn = tx.startMs - tMs;
            if (startIn > 0)
                i = std::max(i, std::min(pairs, size_t(double(startIn) * fs / 1000.0)));
            if (i >= pairs) {
                // starts in a later block: keep it for then
                m_txPos = 0;
                break;
            }
        }
        const size_t n = std::min(pairs - i, m_txAudio.size() - m_txPos);
        fmModulate(m_txAudio.data() + m_txPos, n, fs, 3000.0, m_txOffset, m_txAmp, m_buf.data() + i, m_fmPhase);
        m_txPos += n;
        i += n;
    }
}

void SimGenerator::genAdsb(const device::TuneConfig& cfg, size_t pairs, qint64 tMs)
{
    const double fs = cfg.sampleRate;
    const double rel = 1090e6 - double(cfg.centerHz);
    // a few narrow carriers and a drifting one across the 2 MHz span
    addCarrier(rel + 310000, 0.010f, m_phases[0], fs, pairs);
    addCarrier(rel - 640000, 0.007f, m_phases[1], fs, pairs);
    const double drift = rel - 350000 + 150000 * std::sin(double(tMs % 90000) / 90000.0 * 2 * M_PI);
    addCarrier(drift, 0.006f, m_phases[2], fs, pairs);

    // frames that spilled over from the previous block
    std::fill(m_buf.begin() + long(pairs), m_buf.begin() + long(pairs) + 512, cf());
    for (size_t k = 0; k < m_carryLen && k < pairs; ++k)
        m_buf[k] += m_carry[k];
    m_carryLen = 0;

    const double t0 = double(tMs) / 1000.0;
    const double t1 = t0 + double(pairs) / fs;
    if (m_lastSec < 0 || t0 - m_lastSec > 5.0)
        m_lastSec = t0;
    for (const ModesTx& tx : m_world->modesTransmissions(m_lastSec, t1)) {
        long idx = long(std::lround((tx.tSec - t0) * fs));
        idx = std::max(0L, idx);
        const int bits = tx.frame.size() * 8;
        if (size_t(idx) >= pairs)
            idx = long(pairs) - 1;
        if (size_t(idx) + size_t(modesFrameSamples(bits)) > pairs + 512)
            continue;
        addModesFrame(reinterpret_cast<const uint8_t*>(tx.frame.constData()), bits, tx.amplitude,
                      float(m_rng.uniform(0, 2 * M_PI)), m_buf.data() + idx);
    }
    m_lastSec = t1;
    // keep the tail beyond this block for the next one
    if (m_carry.size() < 512)
        m_carry.assign(512, cf());
    for (size_t k = 0; k < 512; ++k)
        m_carry[k] = m_buf[pairs + k];
    m_carryLen = 512;
}

} // namespace sdrint::sim

namespace sdrint::sim {

void SimGenerator::genMeshcore(const device::TuneConfig& cfg, size_t pairs, qint64 tMs)
{
    const double fs = cfg.sampleRate;
    const double freq = m_world->meshcoreFrequency();
    const double rel = freq - double(cfg.centerHz);
    const qint64 blockMs = qint64(1000.0 * double(pairs) / fs);
    if (m_mcLastMs == 0 || tMs - m_mcLastMs > 5000)
        m_mcLastMs = tMs;
    for (const MeshTx& tx : m_world->meshcoreTransmissions(m_mcLastMs, tMs + blockMs))
        m_mcQueue.push_back(tx);
    m_mcLastMs = tMs + blockMs;

    size_t i = 0;
    while (i < pairs) {
        if (m_mcPos >= m_mcTx.size()) {
            if (m_mcQueue.empty())
                break;
            const MeshTx tx = m_mcQueue.front();
            m_mcQueue.pop_front();
            lora::LoraParams lp;
            LoraSynthParams sp;
            lp.sf = sp.sf = m_world->meshcoreSf();
            lp.cr = 1;
            sp.bandwidth = m_world->meshcoreBandwidth();
            lp.ldro = lora::autoLdro(lp.sf, sp.bandwidth);
            sp.syncWord = lora::kMeshcoreSyncWord;
            sp.sampleRate = fs;
            sp.clockErrorPpm = tx.ppm;
            sp.carrierHz = freq;
            sp.extraOffsetHz = 0;   // moved to its place block by block
            sp.amplitude = tx.amplitude;
            m_mcTx = loraFrameIq(lora::encodeFrame(tx.frame, lp), sp);
            m_mcPos = 0;
            const qint64 startIn = tx.startMs - tMs;
            if (startIn > 0)
                i = std::max(i, std::min(pairs, size_t(double(startIn) * fs / 1000.0)));
            if (i >= pairs)
                break;
        }
        // made at 0 Hz and moved to where the dongle is now: a sweep may
        // retune in the middle of a packet; the transmitter stays put
        const size_t n = std::min(pairs - i, m_mcTx.size() - m_mcPos);
        const double step = 2 * M_PI * rel / fs;
        if (std::fabs(rel) < fs / 2) {   // else outside the dongle's band
            for (size_t k = 0; k < n; ++k) {
                m_buf[i + k] += m_mcTx[m_mcPos + k] * cf(float(std::cos(m_mcPhase)), float(std::sin(m_mcPhase)));
                m_mcPhase += step;
            }
            m_mcPhase = std::remainder(m_mcPhase, 2 * M_PI);
        }
        m_mcPos += n;
        i += n;
    }
}

void SimGenerator::genMesh(const device::TuneConfig& cfg, size_t pairs, qint64 tMs)
{
    const double fs = cfg.sampleRate;
    const double freq = m_world->meshFrequency();
    const double rel = freq - double(cfg.centerHz);
    const qint64 blockMs = qint64(1000.0 * double(pairs) / fs);
    if (m_meshLastMs == 0 || tMs - m_meshLastMs > 5000)
        m_meshLastMs = tMs;
    for (const MeshTx& tx : m_world->meshTransmissions(m_meshLastMs, tMs + blockMs))
        m_meshQueue.push_back(tx);
    m_meshLastMs = tMs + blockMs;

    size_t i = 0;
    while (i < pairs) {
        if (m_meshPos >= m_meshTx.size()) {
            if (m_meshQueue.empty())
                break;
            const MeshTx tx = m_meshQueue.front();
            m_meshQueue.pop_front();
            const auto preset = lora::meshPreset(m_world->meshPreset());
            lora::LoraParams lp;
            LoraSynthParams sp;
            if (preset) {
                lp.sf = sp.sf = preset->sf;
                lp.cr = preset->cr;
                sp.bandwidth = preset->bandwidth;
            }
            lp.ldro = lora::autoLdro(lp.sf, sp.bandwidth);
            sp.sampleRate = fs;
            sp.clockErrorPpm = tx.ppm;
            sp.carrierHz = freq;
            sp.extraOffsetHz = 0;   // moved to its place block by block
            sp.amplitude = tx.amplitude;
            m_meshTx = loraFrameIq(lora::encodeFrame(tx.frame, lp), sp);
            m_meshPos = 0;
            const qint64 startIn = tx.startMs - tMs;
            if (startIn > 0)
                i = std::max(i, std::min(pairs, size_t(double(startIn) * fs / 1000.0)));
            if (i >= pairs)
                break;
        }
        // made at 0 Hz and moved to where the dongle is now: a sweep may
        // retune in the middle of a packet; the transmitter stays put
        const size_t n = std::min(pairs - i, m_meshTx.size() - m_meshPos);
        const double step = 2 * M_PI * rel / fs;
        if (std::fabs(rel) < fs / 2) {   // else outside the dongle's band
            for (size_t k = 0; k < n; ++k) {
                m_buf[i + k] += m_meshTx[m_meshPos + k] * cf(float(std::cos(m_meshPhase)), float(std::sin(m_meshPhase)));
                m_meshPhase += step;
            }
            m_meshPhase = std::remainder(m_meshPhase, 2 * M_PI);
        }
        m_meshPos += n;
        i += n;
    }
}
} // namespace sdrint::sim
