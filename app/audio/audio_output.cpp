// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "audio/audio_output.h"

#include <QAudioSink>
#include <QIODevice>
#include <QMediaDevices>
#include <QMutex>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

namespace sdrint::ui {

// Mono float samples at the device rate, read by the audio sink (pull mode,
// possibly on an audio thread). Never runs dry: missing samples are silence.
class AudioRing : public QIODevice {
public:
    AudioRing(const QAudioFormat& fmt) : m_fmt(fmt)
    {
        m_rate = std::max(8000, fmt.sampleRate());
        m_buf.assign(size_t(m_rate) * 2, 0.0f);   // 2 s
    }

    void setGain(float g) { m_gain.store(g); }

    void write(const float* x, size_t n)
    {
        QMutexLocker l(&m_mutex);
        const size_t cap = m_buf.size();
        for (size_t i = 0; i < n; ++i) {
            m_buf[(m_head + m_count) % cap] = x[i];
            if (m_count < cap)
                ++m_count;
            else
                m_head = (m_head + 1) % cap;
        }
        // too far behind: keep only the newest ~150 ms
        const size_t maxQueued = size_t(m_rate) * 6 / 10;
        const size_t keep = size_t(m_rate) * 15 / 100;
        if (m_count > maxQueued) {
            m_head = (m_head + (m_count - keep)) % cap;
            m_count = keep;
        }
        if (m_prebuffer && m_count >= size_t(m_rate) * 12 / 100)
            m_prebuffer = false;
    }

    void clear()
    {
        QMutexLocker l(&m_mutex);
        m_count = 0;
        m_prebuffer = true;
    }

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return (1 << 16) + QIODevice::bytesAvailable(); }

protected:
    qint64 writeData(const char*, qint64) override { return -1; }

    qint64 readData(char* data, qint64 maxlen) override
    {
        const int ch = std::max(1, m_fmt.channelCount());
        const int bps = std::max(1, m_fmt.bytesPerSample());
        const qint64 frameBytes = qint64(ch) * bps;
        const qint64 frames = maxlen / frameBytes;
        if (frames <= 0)
            return 0;
        const float g = m_gain.load();
        QMutexLocker l(&m_mutex);
        const size_t cap = m_buf.size();
        char* p = data;
        for (qint64 i = 0; i < frames; ++i) {
            float v = 0;
            if (!m_prebuffer && m_count > 0) {
                v = m_buf[m_head];
                m_head = (m_head + 1) % cap;
                --m_count;
                if (m_count == 0)
                    m_prebuffer = true;   // ran dry: build up a cushion again
            }
            v = std::clamp(v * g, -1.0f, 1.0f);
            for (int c = 0; c < ch; ++c) {
                switch (m_fmt.sampleFormat()) {
                case QAudioFormat::UInt8: *reinterpret_cast<quint8*>(p) = quint8(std::lround(v * 127.0f) + 128); break;
                case QAudioFormat::Int16: qToLittleEndian<qint16>(qint16(std::lround(v * 32767.0f)), p); break;
                case QAudioFormat::Int32: qToLittleEndian<qint32>(qint32(std::lround(double(v) * 2147483647.0)), p); break;
                case QAudioFormat::Float: std::memcpy(p, &v, sizeof v); break;
                default: std::memset(p, 0, size_t(bps)); break;
                }
                p += bps;
            }
        }
        return frames * frameBytes;
    }

private:
    QAudioFormat m_fmt;
    int m_rate = 48000;
    QMutex m_mutex;
    std::vector<float> m_buf;
    size_t m_head = 0, m_count = 0;
    bool m_prebuffer = true;
    std::atomic<float> m_gain{0.8f};
};

TunerAudio::TunerAudio(QObject* parent) : QObject(parent)
{
    m_devices = new QMediaDevices(this);
    connect(m_devices, &QMediaDevices::audioOutputsChanged, this, [this] {
        if (QMediaDevices::defaultAudioOutput().id() != m_device.id()) {
            closeDevice();
            openDevice();
            emit deviceChanged();
        }
    });
    openDevice();
}

TunerAudio::~TunerAudio()
{
    closeDevice();
}

void TunerAudio::openDevice()
{
    m_device = QMediaDevices::defaultAudioOutput();
    if (m_device.isNull()) {
        m_problem = tr("No audio output device found.");
        return;
    }
    QAudioFormat want;
    want.setSampleRate(32000);
    want.setChannelCount(1);
    want.setSampleFormat(QAudioFormat::Int16);
    m_format = m_device.isFormatSupported(want) ? want : m_device.preferredFormat();
    if (m_format.sampleFormat() == QAudioFormat::Unknown || m_format.sampleRate() <= 0) {
        m_problem = tr("The audio device %1 offers no usable format.").arg(m_device.description());
        return;
    }
    m_ring = std::make_unique<AudioRing>(m_format);
    m_ring->open(QIODevice::ReadOnly);
    m_ring->setGain(m_muted ? 0.0f : float(m_volume));
    m_sink = new QAudioSink(m_device, m_format, this);
    // ~80 ms device buffer: low latency, still safe against hiccups
    m_sink->setBufferSize(qsizetype(m_format.bytesForDuration(80000)));
    m_sink->start(m_ring.get());
    m_problem = m_sink->error() == QAudio::NoError ? QString() : tr("Audio could not be started on %1.").arg(m_device.description());
    m_pos = 0;
}

void TunerAudio::closeDevice()
{
    if (m_sink) {
        m_sink->stop();
        delete m_sink;
        m_sink = nullptr;
    }
    m_ring.reset();
}

QString TunerAudio::deviceName() const
{
    return m_device.isNull() ? QString() : m_device.description();
}

void TunerAudio::setMuted(bool muted)
{
    m_muted = muted;
    if (m_ring)
        m_ring->setGain(m_muted ? 0.0f : float(m_volume));
    if (muted)
        clear();
}

void TunerAudio::setVolume(double v)
{
    m_volume = std::clamp(v, 0.0, 1.5);
    if (m_ring)
        m_ring->setGain(m_muted ? 0.0f : float(m_volume));
}

void TunerAudio::clear()
{
    if (m_ring)
        m_ring->clear();
}

void TunerAudio::push(const QByteArray& pcm, int inputRate)
{
    if (!m_ring || m_muted || inputRate <= 0)
        return;
    const int n = int(pcm.size() / 2);
    if (n <= 0)
        return;
    const auto* src = reinterpret_cast<const uchar*>(pcm.constData());
    const int outRate = m_format.sampleRate();
    std::vector<float> out;
    if (outRate == inputRate) {
        out.resize(size_t(n));
        for (int i = 0; i < n; ++i)
            out[size_t(i)] = qFromLittleEndian<qint16>(src + 2 * i) / 32768.0f;
    } else {
        // linear interpolation; m_pos is the read position relative to the
        // previous block's last sample (m_last)
        const double step = double(inputRate) / outRate;
        out.reserve(size_t(double(n) / step) + 2);
        auto sample = [&](int i) { return i < 0 ? m_last : qFromLittleEndian<qint16>(src + 2 * i) / 32768.0f; };
        double pos = m_pos;   // in input samples, -1 = m_last
        while (pos < n - 1) {
            const int i = int(std::floor(pos));
            const float f = float(pos - i);
            out.push_back(sample(i) * (1 - f) + sample(i + 1) * f);
            pos += step;
        }
        m_pos = pos - n;   // relative to the new last sample (index -1 next time)
        m_last = sample(n - 1);
    }
    m_ring->write(out.data(), out.size());
}

} // namespace sdrint::ui
