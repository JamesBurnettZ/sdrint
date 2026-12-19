// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "sim/lora_synth.h"

#include "lora/meshtastic_proto.h"

#include <cmath>

namespace sdrint::sim {

QByteArray meshtasticTestFrame(quint32 from, quint32 to, quint32 id, int hopLimit, int hopStart, uint8_t channelHash,
                               int payloadBytes, Rng& rng)
{
    QByteArray b;
    for (quint32 v : {to, from, id})
        for (int k = 0; k < 4; ++k)
            b.append(char((v >> (8 * k)) & 0xFF));
    b.append(char((hopLimit & 7) | ((hopStart & 7) << 5)));
    b.append(char(channelHash));
    b.append(char(0));
    b.append(char(from & 0xFF));
    for (int i = 0; i < payloadBytes; ++i)
        b.append(char(rng.next() & 0xFF));
    return b;
}

QByteArray meshtasticPacket(quint32 from, quint32 to, quint32 id, int hopLimit, int hopStart,
                            const lora::MeshChannelKey& channel, int portnum, const QByteArray& payload)
{
    Rng none(1);
    QByteArray b = meshtasticTestFrame(from, to, id, hopLimit, hopStart, channel.hash(), 0, none);
    const QByteArray plain = lora::encodeMeshData(portnum, payload);
    const QByteArray key = channel.aesKey();
    b.append(key.isEmpty() ? plain : lora::meshCrypt(key, from, id, plain));
    return b;
}

std::vector<cf> loraFrameIq(const std::vector<int>& dataIds, const LoraSynthParams& p)
{
    const int n = 1 << p.sf;
    const double drift = p.clockErrorPpm * 1e-6;
    const double chipRate = p.bandwidth * (1.0 + drift);
    const double cfo = p.carrierHz * drift + p.extraOffsetHz;

    struct Sym {
        int id;
        bool down;
        double chips;
    };
    std::vector<Sym> syms;
    for (int i = 0; i < p.preamble; ++i)
        syms.push_back({0, false, double(n)});
    syms.push_back({((p.syncWord >> 4) & 0xF) * 8, false, double(n)});
    syms.push_back({(p.syncWord & 0xF) * 8, false, double(n)});
    syms.push_back({0, true, double(n)});
    syms.push_back({0, true, double(n)});
    syms.push_back({0, true, n / 4.0});
    for (int id : dataIds)
        syms.push_back({id, false, double(n)});

    double totalChips = 0;
    for (const Sym& s : syms)
        totalChips += s.chips;
    const size_t total = size_t(std::ceil(totalChips / chipRate * p.sampleRate)) + 1;
    std::vector<cf> out(total);

    size_t k = 0;
    double symStartChip = 0;
    for (const Sym& s : syms) {
        const double symEndChip = symStartChip + s.chips;
        for (; k < total; ++k) {
            const double t = double(k) / p.sampleRate;
            const double chip = t * chipRate;
            if (chip >= symEndChip)
                break;
            const double c = chip - symStartChip;
            double ph;
            if (s.down) {
                ph = -2.0 * M_PI * (c * c / (2.0 * n) - 0.5 * c);
            } else {
                const double slope = (c < n - s.id) ? (double(s.id) / n - 0.5) : (double(s.id) / n - 1.5);
                ph = 2.0 * M_PI * (c * c / (2.0 * n) + slope * c);
            }
            ph += 2.0 * M_PI * cfo * t;
            out[k] = cf(float(p.amplitude * std::cos(ph)), float(p.amplitude * std::sin(ph)));
        }
        symStartChip = symEndChip;
    }
    out.resize(k);
    return out;
}

} // namespace sdrint::sim
