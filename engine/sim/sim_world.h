// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The simulated world behind --simulate: fake APRS stations and ADS-B
// aircraft moving around the home location. The simulated dongles turn its
// transmissions into IQ samples (in memory only), which then go through the
// real receive chains and decoders.
#pragma once

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>

#include "sim/lora_synth.h"
#include "sim/signal_synth.h"

namespace sdrint::sim {

struct AprsTx {
    qint64 startMs = 0;
    QByteArray frame;        // AX.25 frame without FCS
    double freqErrorHz = 0;  // transmitter frequency error
    float amplitude = 0.3f;
    QString tnc2;            // for tests / logs
};

struct ModesTx {
    double tSec = 0;         // world time in seconds
    QByteArray frame;        // 7 or 14 bytes
    float amplitude = 0.3f;
};

// A Meshtastic or MeshCore packet.
struct MeshTx {
    qint64 startMs = 0;
    QByteArray frame;
    double ppm = 0;          // transmitter crystal error
    float amplitude = 0.2f;
};

struct SimMeshNode {
    quint32 id = 0;
    int hopsAway = 0;        // as heard here
    int hopStart = 3;
    qint64 nextTxMs = 0;
    int intervalMs = 60000;
    float amplitude = 0.2f;
    double ppm = 0;
    QString longName, shortName;
    double lat = 0, lon = 0;
    bool privateChannel = false;   // the simulated "Family" channel (key in sim/lora_synth.h)
    int seq = 0;                   // which content comes next
};

// A MeshCore node that sends adverts (name, type, position).
struct SimMeshcoreNode {
    QByteArray publicKey;    // 32 bytes
    int nodeType = 1;
    QString name;
    double lat = 0, lon = 0;
    bool sharesPosition = true;
    int hops = 0;
    qint64 nextTxMs = 0;
    int intervalMs = 60000;
    float amplitude = 0.2f;
    double ppm = 0;
};

struct SimStation {
    QString call;
    QString kind;            // fixed, mobile, mice, weather, object, digi, messenger
    double lat = 0, lon = 0;
    double speedKmh = 0;
    double courseDeg = 0;
    double altitudeM = 0;
    qint64 nextTxMs = 0;
    int intervalMs = 30000;
    int seq = 0;
    float amplitude = 0.3f;
    double freqErr = 0;
};

struct SimAircraft {
    uint32_t icao = 0;
    QString callsign;
    double lat = 0, lon = 0;
    double altitudeFt = 0;
    double speedKt = 0;
    double trackDeg = 0;
    double vrateFpm = 0;
    double nextSquitter = 0;
    double nextIdent = 0;
    double nextVelocity = 0;
    bool oddNext = false;
    int category = 3;          // ADS-B emitter category in set A (3 = large, 7 = rotorcraft)
};

class SimWorld {
public:
    SimWorld(double homeLat, double homeLon, double aprsFreqHz, uint64_t seed = 20261118);

    void setHome(double lat, double lon);
    void setAprsFrequency(double hz);
    double aprsFrequency() const;
    void setMeshcore(double freqHz, int sf, double bandwidthHz);
    double meshcoreFrequency() const;
    int meshcoreSf() const;
    double meshcoreBandwidth() const;
    // MeshCore adverts starting in [fromMs, toMs) (MeshTx.frame is the whole packet).
    QList<MeshTx> meshcoreTransmissions(qint64 fromMs, qint64 toMs);
    QList<SimMeshcoreNode> meshcoreNodes() const;
    void setMesh(double freqHz, const QString& preset);
    double meshFrequency() const;
    QString meshPreset() const;
    // Meshtastic packets starting in [fromMs, toMs).
    QList<MeshTx> meshTransmissions(qint64 fromMs, qint64 toMs);
    QList<SimMeshNode> meshNodes() const;
    double homeLat() const { return m_homeLat; }
    double homeLon() const { return m_homeLon; }

    // APRS transmissions starting in [fromMs, toMs).
    QList<AprsTx> aprsTransmissions(qint64 fromMs, qint64 toMs);
    // Mode S frames transmitted in [fromSec, toSec).
    QList<ModesTx> modesTransmissions(double fromSec, double toSec);

    QList<SimStation> stations() const;
    QList<SimAircraft> aircraft() const;
    // Shortens all APRS intervals (tests, self test).
    void setAprsIntervalScale(double s);

private:
    void populate();
    void moveAircraft(SimAircraft& a, double dtSec);
    void respawn(SimAircraft& a, bool atEdge);
    QByteArray makeAprsInfo(SimStation& s, qint64 nowMs, QString* dest);

    mutable QMutex m_mutex;
    double m_homeLat, m_homeLon;
    double m_aprsFreq;
    Rng m_rng;
    QList<SimStation> m_stations;
    QList<SimAircraft> m_aircraft;
    QList<SimMeshcoreNode> m_meshcoreNodes;
    double m_meshcoreFreq = 910.525e6;
    int m_meshcoreSf = 7;
    double m_meshcoreBw = 62500;
    QList<SimMeshNode> m_meshNodes;
    double m_meshFreq = 906.875e6;
    QString m_meshPreset = QStringLiteral("LongFast");
    double m_lastMoveSec = -1;
    double m_intervalScale = 1.0;
};

// Encoders used by the simulator (and tests).
QByteArray aprsUncompressedPosition(double lat, double lon, char table, char code);
QByteArray aprsCompressedPosition(double lat, double lon, char table, char code, double courseDeg, double speedKt);
// Mic-E: returns the info field; *dest receives the destination callsign.
QByteArray aprsMicE(double lat, double lon, double speedKt, double courseDeg, char table, char code,
                    int altitudeM, QString* dest);

} // namespace sdrint::sim
