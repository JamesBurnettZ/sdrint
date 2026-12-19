// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Plays the audio of the signal in front (16-bit mono PCM at 32 kHz) on the default output
// device. The samples go through a small jitter buffer: playback starts once
// ~120 ms are queued, gaps are filled with silence (the device never runs
// dry, so it never stops), and when more than ~600 ms pile up the oldest
// audio is dropped. If the device does not take 32 kHz mono 16-bit, the audio
// is resampled and converted to the device's preferred format. A change of
// the default output device (headphones plugged in, ...) is followed.
#pragma once

#include <QAudioDevice>
#include <QAudioFormat>
#include <QByteArray>
#include <QObject>
#include <memory>

class QAudioSink;
class QMediaDevices;

namespace sdrint::ui {

class AudioRing;

class TunerAudio : public QObject {
    Q_OBJECT
public:
    explicit TunerAudio(QObject* parent = nullptr);
    ~TunerAudio() override;

    void setMuted(bool muted);
    bool muted() const { return m_muted; }
    void setVolume(double v);       // 0 .. 1.5 (above 1 amplifies, clipped)
    double volume() const { return m_volume; }

    // 16-bit little-endian mono PCM at inputRate.
    void push(const QByteArray& pcm, int inputRate);
    void clear();                   // drop what is queued (a new frequency)

    QString deviceName() const;
    QString problem() const { return m_problem; }   // empty when audio works

signals:
    void deviceChanged();

private:
    void openDevice();
    void closeDevice();

    QMediaDevices* m_devices = nullptr;
    QAudioDevice m_device;
    QAudioFormat m_format;
    QAudioSink* m_sink = nullptr;
    std::unique_ptr<AudioRing> m_ring;
    bool m_muted = false;
    double m_volume = 0.8;
    QString m_problem;
    // resampler state (input rate -> device rate)
    double m_pos = 0;
    float m_last = 0;
};

} // namespace sdrint::ui
