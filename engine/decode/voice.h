// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// One digital voice decoder: dsd-fme (third_party/dsd-fme) on a thread of its
// own. It is fed discriminator audio and gives a log and the decoded voice.
#pragma once

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QWaitCondition>
#include <atomic>
#include <memory>

class QThread;

namespace sdrint::decode {

class Voice : public QObject {
    Q_OBJECT
public:
    struct Options {
        char mode = 'a';             // which systems, see sdrint_dsd.h
        quint64 p25System = 0;       // Phase 2: WACN, system ID and NAC
        bool operator==(const Options& o) const { return mode == o.mode && p25System == o.p25System; }
    };

    explicit Voice(const Options& o, QObject* parent = nullptr);
    ~Voice() override;   // waits for the thread, which ends within a moment

    // Tells one decoder from the one it replaces: what it said last may still
    // be under way when it is gone.
    quint64 id() const { return m_id; }
    void write(const QByteArray& pcm48k);   // 16 bit; dropped if it cannot keep up
    void stop();                            // without waiting
    void setSlot(int slot) { m_slot = slot; }   // Phase 2: the time slot to play from now on; 0: both

signals:   // from its thread
    void text(quint64 id, const QByteArray& log);
    void audio(quint64 id, const QByteArray& pcm8k);   // 16 bit, one channel or two

private:
    void run();
    size_t read(short* to, size_t count);

    const Options m_options;
    const quint64 m_id;
    std::unique_ptr<QThread> m_thread;
    QMutex m_mutex;
    QWaitCondition m_wake;
    QByteArray m_in;
    qsizetype m_at = 0;
    bool m_stop = false;
    std::atomic<int> m_slot{0};
};

} // namespace sdrint::decode
