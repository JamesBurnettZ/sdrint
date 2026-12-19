// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// LoRa frames as complex baseband samples, for tests and --simulate (in
// memory only; never connected to a radio).
#pragma once

#include "sim/signal_synth.h"
#include "lora/meshtastic_crypto.h"

#include <QByteArray>
#include <vector>

namespace sdrint::sim {

struct LoraSynthParams {
    int sf = 11;
    double bandwidth = 250000;
    double sampleRate = 1000000;
    int preamble = 16;
    int syncWord = 0x2B;
    double clockErrorPpm = 0;     // transmitter crystal error (carrier and chip clock)
    double carrierHz = 906.875e6; // to turn the crystal error into a frequency offset
    double extraOffsetHz = 0;     // where the channel sits in the generated baseband
    float amplitude = 0.3f;
};

// A Meshtastic-shaped frame for tests and the simulator: the 16-byte
// cleartext header followed by random bytes standing in for the encrypted
// payload (nothing is encrypted; there is no key).
QByteArray meshtasticTestFrame(quint32 from, quint32 to, quint32 id, int hopLimit, int hopStart, uint8_t channelHash,
                               int payloadBytes, Rng& rng);

// A real Meshtastic packet as a node would send it: the 16-byte header and a
// Data message (portnum + payload) encrypted with the channel key.
QByteArray meshtasticPacket(quint32 from, quint32 to, quint32 id, int hopLimit, int hopStart,
                            const lora::MeshChannelKey& channel, int portnum, const QByteArray& payload);

// The simulator's private channel (a made-up key, to try Settings > Meshtastic keys).
inline const char* kSimPrivateChannelName = "Family";
inline const char* kSimPrivateChannelKey = "U0RSSW50U2ltRmFtaWx5IQ==";   // "SDRIntSimFamily!"

// Preamble, sync word, 2.25 downchirps, then the data chirps (ids 0..2^sf-1).
std::vector<cf> loraFrameIq(const std::vector<int>& dataIds, const LoraSynthParams& p);

} // namespace sdrint::sim
