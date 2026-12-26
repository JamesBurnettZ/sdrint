// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/lora_collector.h"

#include "lora/lorawan.h"
#include "lora/meshcore.h"
#include "lora/meshtastic.h"

#include <algorithm>
#include <cmath>

namespace sdrint {

namespace {
constexpr double kHistorySec = 1.5;
constexpr double kScanSec = 0.060;     // one search: as long as a sweep step
constexpr double kIdleSec = 180;       // a channel that is not heard this long is let go
constexpr double kGapSec = 0.3;        // quiet this long on a channel: the next is another transmission
constexpr int kMeshtasticSync = 0x2B;
constexpr int kPrivateSync = 0x12;     // MeshCore, and private LoRaWAN networks

QString presetOf(int sf, double bw)
{
    for (const lora::MeshPreset& p : lora::meshPresets())
        if (p.sf == sf && p.bandwidth == bw)
            return p.name;
    return {};
}
} // namespace

LoraCollector::LoraCollector(QObject* parent) : RadioCollector(QStringLiteral("lora"), QStringLiteral("LoRa"), parent)
{
    qRegisterMetaType<radio::LoraDetection>();
    m_thread = std::thread([this] { scanLoop(); });
}

LoraCollector::~LoraCollector()
{
    {
        std::lock_guard<std::mutex> l(m_jobMutex);
        m_quit = true;
    }
    m_jobCv.notify_all();
    m_thread.join();
}

double LoraCollector::centerHz() const
{
    return frequencies().value(0, 906.5e6);
}

void LoraCollector::setChannels(const QList<lora::MeshChannelKey>& channels)
{
    QList<lora::MeshChannelKey> all = channels;
    // With the public key allowed, also the "simple" keys 2..10 (the default
    // key with its last byte counted up), which many pick in the app.
    if (std::any_of(channels.begin(), channels.end(), [](const lora::MeshChannelKey& k) { return k.builtin; }))
        for (const lora::MeshPreset& p : lora::meshPresets())
            for (int i = 2; i <= 10; ++i) {
                lora::MeshChannelKey k;
                k.name = p.name;
                k.psk = QByteArray(1, char(i));
                k.builtin = true;
                all << k;
            }
    QMutexLocker l(&m_keyMutex);
    m_keys = all;
}

void LoraCollector::configureChain(double rate, double center)
{
    {
        std::lock_guard<std::mutex> l(m_jobMutex);   // the search thread reads it
        m_center = center;
    }
    m_rateNow = rate;
    m_count = 0;
    m_chans.clear();
    m_activeChannels.store(0);
    m_hist.assign(size_t(kHistorySec * rate), dsp::cf());
    m_histAt = 0;
    m_histFull = false;
    m_scanBuf.clear();
    std::lock_guard<std::mutex> l(m_jobMutex);
    m_found.clear();
    m_jobReady = false;
}

void LoraCollector::Chan::feed(const dsp::cf* x, size_t n)
{
    mixed.resize(n);
    low.resize(n / size_t(fir.decimation()) + 2);
    nco.mix(x, mixed.data(), n);
    const size_t m = fir.process(mixed.data(), n, low.data());
    rx->processComplex(low.data(), m);
}

void LoraCollector::found(const radio::LoraDetection& d)
{
    if (addChannel(d)) {
        noteDetected();
        emit channelHeard(d);
    }
}

bool LoraCollector::addChannel(const radio::LoraDetection& d)
{
    const quint64 gap = quint64(kGapSec * m_rateNow);
    // The same chirp rate (SF9 at 125 kHz and SF11 at 250 kHz, say) over a
    // channel heard just now: the search may have told the setting wrong.
    // It gets a decoder, to be sure, but is not another transmission.
    auto rate = [](double bw, int sf) { return bw * bw / double(1 << sf); };
    bool echo = false;
    Chan* known = nullptr;
    for (const auto& c : m_chans) {
        if (c->sf == d.sf && c->bw == d.bandwidth && std::fabs(c->freqHz - d.freqHz) < d.bandwidth / 2)
            known = c.get();
        else
            echo |= std::fabs(rate(c->bw, c->sf) / rate(d.bandwidth, d.sf) - 1) < 0.01
                    && std::fabs(c->freqHz - d.freqHz) < std::max(c->bw, d.bandwidth) / 2 && m_count - c->lastFound <= gap;
    }
    if (known) {
        const bool again = m_count - known->lastFound > gap;
        known->lastSample = known->lastFound = m_count;   // it is still there
        return again && !echo;
    }
    if (std::fabs(d.freqHz - m_center) > m_rateNow / 2 - d.bandwidth / 2)
        return false;   // at the edge: its other half is not received
    if (int(m_chans.size()) >= kMaxChannels) {   // the one heard least lately makes room
        auto oldest = std::min_element(m_chans.begin(), m_chans.end(),
                                       [](const auto& a, const auto& b) { return a->lastSample < b->lastSample; });
        m_chans.erase(oldest);
    }
    auto c = std::make_unique<Chan>();
    c->freqHz = d.freqHz;
    c->bw = d.bandwidth;
    c->sf = d.sf;
    c->lastSample = c->lastFound = m_count;
    // to 0 Hz, and down to four samples a chip
    const int decim = std::max(1, int(std::lround(m_rateNow / (4 * d.bandwidth))));
    c->nco.setFrequency(m_center - d.freqHz, m_rateNow);
    c->fir.configure(dsp::designLowpass((8 * decim) | 1, d.bandwidth * 0.6, m_rateNow), decim);
    lora::LoraRxConfig rc;
    rc.inputRate = m_rateNow / decim;
    rc.bandwidth = d.bandwidth;
    rc.sf = d.sf;
    rc.offsetHz = 0;
    rc.carrierHz = d.freqHz;
    rc.syncWord = -1;   // any: it is reported
    c->rx = std::make_unique<lora::LoraReceiver>(rc);
    Chan* raw = c.get();
    c->rx->setCallback([this, raw](const lora::LoraPacket& p) { onPacket(*raw, p); });
    // the last 1.5 s first: the packet it was found in
    if (m_histFull)
        raw->feed(m_hist.data() + m_histAt, m_hist.size() - m_histAt);
    raw->feed(m_hist.data(), m_histAt);
    m_chans.push_back(std::move(c));
    m_activeChannels.store(int(m_chans.size()));
    return !echo;
}

void LoraCollector::processBlock(const dsp::cf* x, size_t n)
{
    // the history ring
    for (size_t done = 0; done < n;) {
        const size_t k = std::min(n - done, m_hist.size() - m_histAt);
        std::copy(x + done, x + done + k, m_hist.begin() + std::ptrdiff_t(m_histAt));
        m_histAt += k;
        done += k;
        if (m_histAt == m_hist.size()) {
            m_histAt = 0;
            m_histFull = true;
        }
    }
    m_count += n;
    // what the search found
    std::vector<radio::LoraDetection> got;
    {
        std::lock_guard<std::mutex> l(m_jobMutex);
        got.swap(m_found);
    }
    for (const radio::LoraDetection& d : got)
        found(d);
    for (auto& c : m_chans)
        c->feed(x, n);
    // channels not heard for a long time are let go
    const quint64 idle = quint64(kIdleSec * m_rateNow);
    const size_t before = m_chans.size();
    m_chans.erase(std::remove_if(m_chans.begin(), m_chans.end(), [&](const auto& c) { return m_count - c->lastSample > idle; }),
                  m_chans.end());
    if (m_chans.size() != before)
        m_activeChannels.store(int(m_chans.size()));
    // the next search
    m_scanBuf.insert(m_scanBuf.end(), x, x + n);
    if (m_scanBuf.size() >= size_t(kScanSec * m_rateNow))
        handOver();
}

void LoraCollector::handOver()
{
    if (m_sync) {
        if (!m_scanner || m_scanner->sampleRate() != m_rateNow)
            m_scanner = std::make_unique<radio::LoraScanner>(m_rateNow);
        for (const radio::LoraDetection& d : m_scanner->scan(m_scanBuf.data(), m_scanBuf.size(), m_center))
            found(d);
        m_scanBuf.clear();
        return;
    }
    std::lock_guard<std::mutex> l(m_jobMutex);
    if (!m_jobReady) {   // else the search is behind: these 60 ms are not searched
        m_job.swap(m_scanBuf);
        m_jobCenter = m_center;
        m_jobRate = m_rateNow;
        m_jobReady = true;
        m_jobCv.notify_one();
    }
    m_scanBuf.clear();
}

void LoraCollector::scanLoop()
{
    std::vector<dsp::cf> job;
    std::unique_ptr<radio::LoraScanner> scanner;
    for (;;) {
        double center = 0, rate = 0;
        {
            std::unique_lock<std::mutex> l(m_jobMutex);
            m_jobCv.wait(l, [this] { return m_quit || m_jobReady; });
            if (m_quit)
                return;
            job.swap(m_job);
            center = m_jobCenter;
            rate = m_jobRate;
            m_jobReady = false;
        }
        if (!scanner || scanner->sampleRate() != rate)
            scanner = std::make_unique<radio::LoraScanner>(rate);
        const std::vector<radio::LoraDetection> found = scanner->scan(job.data(), job.size(), center);
        if (found.empty())
            continue;
        std::lock_guard<std::mutex> l(m_jobMutex);
        if (center == m_center)   // not from before a retune
            m_found.insert(m_found.end(), found.begin(), found.end());
    }
}

void LoraCollector::onPacket(Chan& c, const lora::LoraPacket& p)
{
    c.lastSample = m_count;
    lora::LoraRadioInfo r;
    r.freqHz = c.freqHz;
    r.sf = c.sf;
    r.bandwidth = c.bw;
    r.rssiDb = p.rssiDb;
    r.snrDb = p.snrDb;
    r.cfoHz = p.cfoHz;
    r.syncWord = p.syncWord;
    const qint64 now = sampleTimeMs();
    const QByteArray& bytes = p.frame.payload;

    if (p.syncWord == kMeshtasticSync) {
        if (const auto h = lora::parseMeshHeader(bytes)) {
            lora::MeshRadioInfo mr;
            mr.freqMhz = c.freqHz / 1e6;
            mr.preset = presetOf(c.sf, c.bw);
            mr.rssiDb = p.rssiDb;
            mr.snrDb = p.snrDb;
            mr.cfoHz = p.cfoHz;
            mr.codingRate = p.frame.header.cr;
            mr.correctedCodewords = p.frame.correctedCodewords;
            Event e = lora::meshEvent(*h, mr, now);
            QList<lora::MeshChannelKey> keys;
            {
                QMutexLocker l(&m_keyMutex);
                keys = m_keys;
            }
            if (lora::meshDecodeInto(e, *h, bytes.mid(16), keys, &m_names) == 0 && m_names.contains(h->from))
                e.name = m_names.value(h->from);
            e.payload.insert(QStringLiteral("network"), QStringLiteral("Meshtastic"));
            lora::addLoraRadio(e, r);
            emitEvent(e);
            return;
        }
    }
    if (p.syncWord == kPrivateSync) {
        if (const auto pkt = lora::parseMeshcorePacket(bytes)) {
            if (pkt->payloadType == lora::kMeshcorePayloadAdvert) {
                if (const auto adv = lora::parseMeshcoreAdvert(pkt->payload)) {
                    lora::MeshcoreRadioInfo mr;
                    mr.freqMhz = c.freqHz / 1e6;
                    mr.rssiDb = p.rssiDb;
                    mr.snrDb = p.snrDb;
                    mr.cfoHz = p.cfoHz;
                    mr.codingRate = p.frame.header.cr;
                    Event e = lora::meshcoreEvent(*adv, *pkt, mr, now);
                    const QString key = e.sourceId + QString::number(adv->timestamp);
                    if (m_recent.size() > 2000)
                        m_recent.clear();
                    if (m_recent.contains(key) && now - m_recent.value(key) < 60000)
                        return;   // the same advert, through a repeater
                    m_recent.insert(key, now);
                    e.payload.insert(QStringLiteral("network"), QStringLiteral("MeshCore"));
                    lora::addLoraRadio(e, r);
                    emitEvent(e);
                    return;
                }
            }
            // a message, ack or path: encrypted, but it is MeshCore
            Event e = lora::loraRawEvent(bytes, r, now);
            e.payload.insert(QStringLiteral("network"), QStringLiteral("MeshCore"));
            e.sourceId = QStringLiteral("MeshCore %1 MHz").arg(c.freqHz / 1e6, 0, 'f', 4);
            e.name = e.sourceId;
            e.summary = QStringLiteral("MeshCore packet, %1 bytes, encrypted").arg(bytes.size());
            e.payload.insert(QStringLiteral("text"), e.summary);
            emitEvent(e);
            return;
        }
    }
    if (p.syncWord == lora::kLorawanSyncWord || p.syncWord == kPrivateSync) {
        if (const auto f = lora::parseLorawan(bytes)) {
            emitEvent(lora::lorawanEvent(*f, r, now));
            return;
        }
    }
    emitEvent(lora::loraRawEvent(bytes, r, now));
}

} // namespace sdrint
