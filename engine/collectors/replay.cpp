// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/replay.h"

#include "collectors/adsb_collector.h"
#include "collectors/aprs_collector.h"
#include "collectors/mesh_collector.h"

#include <QElapsedTimer>
#include <QFile>
#include <QtEndian>
#include <cstring>

namespace sdrint {

namespace {

constexpr qint64 kChunkBytes = 1 << 20;

struct ScopedConnection {
    QMetaObject::Connection c;
    ~ScopedConnection() { QObject::disconnect(c); }
};

} // namespace

bool readWav(const QString& path, WavData& out, QString* error)
{
    auto fail = [&](const QString& m) {
        if (error)
            *error = m;
        return false;
    };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("Cannot open %1: %2").arg(path, f.errorString()));
    const QByteArray all = f.readAll();
    if (all.size() < 12 || !all.startsWith("RIFF") || all.mid(8, 4) != "WAVE")
        return fail(QStringLiteral("Not a WAV (RIFF/WAVE) file"));
    int pos = 12;
    int format = 0, channels = 0, bits = 0;
    quint32 rate = 0;
    QByteArray data;
    while (pos + 8 <= all.size()) {
        const QByteArray id = all.mid(pos, 4);
        const quint32 len = qFromLittleEndian<quint32>(all.constData() + pos + 4);
        const int body = pos + 8;
        if (id == "fmt " && len >= 16 && body + 16 <= all.size()) {
            format = qFromLittleEndian<quint16>(all.constData() + body);
            channels = qFromLittleEndian<quint16>(all.constData() + body + 2);
            rate = qFromLittleEndian<quint32>(all.constData() + body + 4);
            bits = qFromLittleEndian<quint16>(all.constData() + body + 14);
            if (format == 0xFFFE && len >= 26)   // WAVE_FORMAT_EXTENSIBLE: sub-format in GUID
                format = qFromLittleEndian<quint16>(all.constData() + body + 24);
        } else if (id == "data") {
            data = all.mid(body, int(std::min<qint64>(len, all.size() - body)));
        }
        pos = body + int(len) + (len & 1);
    }
    if (!channels || !rate || data.isEmpty())
        return fail(QStringLiteral("WAV file has no audio data"));
    const int bytesPer = bits / 8;
    if (!((format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (format == 3 && bits == 32)))
        return fail(QStringLiteral("Unsupported WAV format (use PCM 8/16/24/32-bit or 32-bit float)"));
    const qint64 frames = data.size() / (bytesPer * channels);
    out.sampleRate = rate;
    out.channels = channels;
    out.mono.resize(size_t(frames));
    const char* p = data.constData();
    for (qint64 i = 0; i < frames; ++i) {
        const char* s = p + i * bytesPer * channels;   // first channel
        float v = 0;
        if (format == 3) {
            std::memcpy(&v, s, 4);
        } else if (bits == 8) {
            v = (uint8_t(s[0]) - 128) / 128.0f;
        } else if (bits == 16) {
            v = qFromLittleEndian<qint16>(s) / 32768.0f;
        } else if (bits == 24) {
            const int32_t x = (int32_t(uint8_t(s[0])) | (int32_t(uint8_t(s[1])) << 8) | (int32_t(int8_t(s[2])) << 16));
            v = x / 8388608.0f;
        } else {
            v = float(qFromLittleEndian<qint32>(s) / 2147483648.0);
        }
        out.mono[size_t(i)] = v;
    }
    return true;
}

bool writeWav16(const QString& path, const std::vector<float>& mono, int sampleRate, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    QByteArray b;
    auto u32 = [&b](quint32 v) {
        char t[4];
        qToLittleEndian(v, t);
        b.append(t, 4);
    };
    auto u16 = [&b](quint16 v) {
        char t[2];
        qToLittleEndian(v, t);
        b.append(t, 2);
    };
    const quint32 dataLen = quint32(mono.size() * 2);
    b.append("RIFF");
    u32(36 + dataLen);
    b.append("WAVEfmt ");
    u32(16);
    u16(1);
    u16(1);
    u32(quint32(sampleRate));
    u32(quint32(sampleRate * 2));
    u16(2);
    u16(16);
    b.append("data");
    u32(dataLen);
    for (float v : mono)
        u16(quint16(qint16(std::clamp(v, -1.f, 1.f) * 32767.f)));
    return f.write(b) == b.size();
}

ReplayResult replayAprsIq(const QString& path, double sampleRate, double offsetHz, AprsCollector& c,
                          const EventSink& sink, std::atomic<bool>* cancel)
{
    ReplayResult r;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = QStringLiteral("Cannot open %1: %2").arg(path, f.errorString());
        return r;
    }
    if (sampleRate < 48000) {
        r.error = QStringLiteral("APRS IQ input needs a sample rate of at least 48000 Hz");
        return r;
    }
    ScopedConnection sc{QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) {
        ++r.events;
        if (sink)
            sink(e);
    }, Qt::DirectConnection)};
    c.setOffset(offsetHz);
    c.startOffline(sampleRate);
    c.setOfflineClock(nowUtcMs(), sampleRate);
    QElapsedTimer t;
    t.start();
    while (!f.atEnd()) {
        if (cancel && cancel->load())
            break;
        const QByteArray chunk = f.read(kChunkBytes);
        c.onSamples(reinterpret_cast<const uint8_t*>(chunk.constData()), size_t(chunk.size() & ~1));
        r.samples += quint64(chunk.size() / 2);
    }
    r.processingSec = t.nsecsElapsed() / 1e9;
    r.seconds = double(r.samples) / sampleRate;
    r.ok = true;
    return r;
}

ReplayResult replayAdsbIq(const QString& path, double sampleRate, AdsbCollector& c, const EventSink& sink,
                          std::atomic<bool>* cancel)
{
    ReplayResult r;
    if (std::fabs(sampleRate - 2000000.0) > 1.0) {
        r.error = QStringLiteral("ADS-B IQ input must be sampled at 2000000 Hz (centred on 1090 MHz)");
        return r;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = QStringLiteral("Cannot open %1: %2").arg(path, f.errorString());
        return r;
    }
    ScopedConnection sc{QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) {
        ++r.events;
        if (sink)
            sink(e);
    }, Qt::DirectConnection)};
    c.startOffline(nowUtcMs());
    QElapsedTimer t;
    t.start();
    while (!f.atEnd()) {
        if (cancel && cancel->load())
            break;
        const QByteArray chunk = f.read(kChunkBytes);
        c.processOffline(reinterpret_cast<const uint8_t*>(chunk.constData()), size_t(chunk.size() & ~1));
        r.samples += quint64(chunk.size() / 2);
    }
    r.processingSec = t.nsecsElapsed() / 1e9;
    r.seconds = double(r.samples) / sampleRate;
    r.ok = true;
    return r;
}

ReplayResult replayMeshIq(const QString& path, double sampleRate, double offsetHz, MeshCollector& c,
                          const EventSink& sink, std::atomic<bool>* cancel)
{
    ReplayResult r;
    const auto preset = lora::meshPreset(c.preset());
    const double bw = preset ? preset->bandwidth : 250000;
    const double ratio = sampleRate / bw;
    if (sampleRate < bw || sampleRate > 3200000 || std::fabs(ratio - std::round(ratio)) > 0.01) {
        r.error = QStringLiteral("Meshtastic IQ input needs a sample rate that is a whole multiple of the %1 kHz "
                                 "LoRa bandwidth (e.g. %2 Hz)").arg(bw / 1000).arg(bw * 4, 0, 'f', 0);
        return r;
    }
    if (std::fabs(offsetHz) + bw / 2 > sampleRate / 2) {
        r.error = QStringLiteral("The channel offset puts the LoRa channel outside the recorded bandwidth");
        return r;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = QStringLiteral("Cannot open %1: %2").arg(path, f.errorString());
        return r;
    }
    ScopedConnection sc{QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) {
        ++r.events;
        if (sink)
            sink(e);
    }, Qt::DirectConnection)};
    c.startOffline(sampleRate, offsetHz, nowUtcMs());
    QElapsedTimer t;
    t.start();
    while (!f.atEnd()) {
        if (cancel && cancel->load())
            break;
        const QByteArray chunk = f.read(kChunkBytes);
        c.onSamples(reinterpret_cast<const uint8_t*>(chunk.constData()), size_t(chunk.size() & ~1));
        r.samples += quint64(chunk.size() / 2);
    }
    r.processingSec = t.nsecsElapsed() / 1e9;
    r.seconds = double(r.samples) / sampleRate;
    r.ok = true;
    return r;
}

ReplayResult replayWav(const QString& path, AprsCollector& c, const EventSink& sink, std::atomic<bool>* cancel)
{
    ReplayResult r;
    WavData w;
    if (!readWav(path, w, &r.error))
        return r;
    if (w.sampleRate < 8000) {
        r.error = QStringLiteral("WAV sample rate too low for 1200 baud AFSK");
        return r;
    }
    ScopedConnection sc{QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) {
        ++r.events;
        if (sink)
            sink(e);
    }, Qt::DirectConnection)};
    c.startAudio(w.sampleRate);
    c.setOfflineClock(nowUtcMs(), w.sampleRate);
    QElapsedTimer t;
    t.start();
    const size_t block = 65536;
    for (size_t i = 0; i < w.mono.size(); i += block) {
        if (cancel && cancel->load())
            break;
        c.processAudio(w.mono.data() + i, std::min(block, w.mono.size() - i));
    }
    r.samples = w.mono.size();
    r.processingSec = t.nsecsElapsed() / 1e9;
    r.seconds = double(w.mono.size()) / w.sampleRate;
    r.ok = true;
    return r;
}

} // namespace sdrint
