// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// LoRa physical-layer coding: whitening, explicit header, payload CRC,
// Hamming codes, diagonal interleaving and Gray mapping, between bytes and
// chirp symbol values. Written for SDRInt from the published LoRa reverse
// engineering (Robyns et al. 2018, Tapparel et al. 2020 "An Open-Source LoRa
// Physical Layer Prototype on GNU Radio"); the bit conventions were checked
// against gr-lora_sdr. Receive-only use: the encoder exists for tests and
// the simulator and never drives a radio.
#pragma once

#include <QByteArray>
#include <cstdint>
#include <optional>
#include <vector>

namespace sdrint::lora {

struct LoraParams {
    int sf = 11;          // spreading factor 7..12
    int cr = 1;           // coding rate 1..4 => 4/5 .. 4/8
    bool crc = true;      // payload CRC present
    bool ldro = false;    // low data rate optimisation (symbol time > 16 ms)
    int n() const { return 1 << sf; }
};

// Low data rate optimisation as the radios set it automatically.
bool autoLdro(int sf, double bandwidthHz);

uint8_t whiteningByte(int index);
uint16_t payloadCrc(const QByteArray& payload);   // LoRa's CRC-16 quirk included

// --- transmit side (tests / simulator) ---
// Chirp symbol ids (0..N-1) of the data part (header + payload) of a frame.
std::vector<int> encodeFrame(const QByteArray& payload, const LoraParams& p);

// --- receive side ---
struct LoraHeader {
    int length = 0;
    int cr = 0;
    bool crc = false;
    bool valid = false;   // header checksum OK
};

// Decodes the first 8 symbols (raw FFT argmax values) into the header and
// the payload nibbles carried in the header block.
LoraHeader decodeHeader(const std::vector<int>& rawSymbols, int sf, std::vector<uint8_t>* extraNibbles);
// Number of data symbols (after the 8 header symbols) for a header.
int payloadSymbolCount(const LoraHeader& h, const LoraParams& p);

struct LoraFrame {
    LoraHeader header;
    QByteArray payload;
    bool crcOk = false;
    int correctedCodewords = 0;
};
// Full decode of all data symbols (raw argmax values, header included).
std::optional<LoraFrame> decodeFrame(const std::vector<int>& rawSymbols, const LoraParams& p);

// helpers exposed for tests
int grayEncode(int x);
int grayDecode(int x);
uint8_t hammingEncode(uint8_t nibble, int cr);
uint8_t hammingDecode(uint8_t codeword, int cr, bool* corrected);

} // namespace sdrint::lora
