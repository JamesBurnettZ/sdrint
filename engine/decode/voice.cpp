// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/voice.h"

#include "sdrint_dsd.h"

#include <QThread>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace sdrint::decode {

namespace {
constexpr qsizetype kMaxWaiting = 1024 * 1024;   // about 11 s

quint64 nextId()
{
    static std::atomic<quint64> n{0};
    return ++n;
}
} // namespace

Voice::Voice(const Options& o, QObject* parent) : QObject(parent), m_options(o), m_id(nextId())
{
    static std::once_flag once;
    std::call_once(once, sdrint_dsd_init);
    m_thread.reset(QThread::create([this] { run(); }));
    m_thread->setObjectName(QStringLiteral("voice -f%1").arg(QLatin1Char(o.mode)));
    m_thread->setStackSize(SDRINT_DSD_STACK);
    m_thread->start();
}

Voice::~Voice()
{
    stop();
    m_thread->wait();
}

void Voice::stop()
{
    const QMutexLocker lock(&m_mutex);
    m_stop = true;
    m_wake.wakeAll();
}

void Voice::write(const QByteArray& pcm)
{
    const QMutexLocker lock(&m_mutex);
    if (m_in.size() - m_at > kMaxWaiting)
        return;
    if (m_at) {
        m_in.remove(0, m_at);
        m_at = 0;
    }
    m_in += pcm;
    m_wake.wakeAll();
}

size_t Voice::read(short* to, size_t count)
{
    const QMutexLocker lock(&m_mutex);
    while (!m_stop && m_in.size() - m_at < 2)
        m_wake.wait(&m_mutex);
    if (m_stop)
        return 0;
    const size_t n = std::min(count, size_t(m_in.size() - m_at) / 2);
    std::memcpy(to, m_in.constData() + m_at, n * 2);
    m_at += qsizetype(n * 2);
    return n;
}

void Voice::run()
{
    sdrint_dsd_config c = {};
    c.mode = m_options.mode;
    c.p25_system = m_options.p25System;
    c.slot = m_slot;
    c.slot_now = [](void* me) { return static_cast<Voice*>(me)->m_slot.load(); };
    c.user = this;
    c.read = [](void* me, short* to, size_t count) { return static_cast<Voice*>(me)->read(to, count); };
    c.text = [](void* me, const char* text, size_t bytes) {
        auto* v = static_cast<Voice*>(me);
        emit v->text(v->m_id, QByteArray(text, qsizetype(bytes)));
    };
    c.audio = [](void* me, const short* pcm, size_t bytes) {
        auto* v = static_cast<Voice*>(me);
        emit v->audio(v->m_id, QByteArray(reinterpret_cast<const char*>(pcm), qsizetype(bytes)));
    };
    // It gives up on an internal error: then it starts afresh, a few times.
    for (int i = 0; i < 6; ++i) {
        sdrint_dsd_run(&c);
        const QMutexLocker lock(&m_mutex);
        if (m_stop)
            return;
    }
}

} // namespace sdrint::decode
