// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Offline inputs: recorded raw IQ files (8-bit unsigned interleaved I/Q, as
// written by RTL-SDR tools) and mono WAV audio (for the AFSK demodulator).
// They go through the same collectors as live samples.
#pragma once

#include "core/event.h"

#include <QString>
#include <atomic>
#include <functional>
#include <vector>

namespace sdrint {

class AprsCollector;
class AdsbCollector;

struct ReplayResult {
    bool ok = false;
    QString error;
    quint64 samples = 0;
    int events = 0;
    double seconds = 0;          // duration of the recording
    double processingSec = 0;    // wall time spent decoding
    double realTimeFactor() const { return processingSec > 0 ? seconds / processingSec : 0; }
};

struct WavData {
    double sampleRate = 0;
    int channels = 0;
    std::vector<float> mono;     // first channel (or the mix), -1..1
};

bool readWav(const QString& path, WavData& out, QString* error);
bool writeWav16(const QString& path, const std::vector<float>& mono, int sampleRate, QString* error);

using EventSink = std::function<void(const Event&)>;

// IQ file through the APRS collector. The recording is assumed to be tuned
// offsetHz above the APRS frequency (as SDRInt tunes); use 0 if it was
// centred on the APRS frequency.
ReplayResult replayAprsIq(const QString& path, double sampleRate, double offsetHz, AprsCollector& c,
                          const EventSink& sink, std::atomic<bool>* cancel = nullptr);
// IQ file through the ADS-B collector (2 MS/s, centred on 1090 MHz).
ReplayResult replayAdsbIq(const QString& path, double sampleRate, AdsbCollector& c, const EventSink& sink,
                          std::atomic<bool>* cancel = nullptr);
// IQ file through the Meshtastic (LoRa) collector. offsetHz = recording
// centre minus the channel frequency; the sample rate must be a whole
// multiple of the preset bandwidth (e.g. 1 MS/s for 250 kHz presets).
class MeshCollector;
ReplayResult replayMeshIq(const QString& path, double sampleRate, double offsetHz, MeshCollector& c,
                          const EventSink& sink, std::atomic<bool>* cancel = nullptr);
// Mono WAV (FM-demodulated audio) through the APRS AFSK demodulators.
ReplayResult replayWav(const QString& path, AprsCollector& c, const EventSink& sink,
                       std::atomic<bool>* cancel = nullptr);

} // namespace sdrint
