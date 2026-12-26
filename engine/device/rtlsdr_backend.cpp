// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The only file that talks to librtlsdr and libusb directly.
#include "device/rtlsdr_backend.h"

#include "device/known_ids.h"

#include <QDateTime>
#include <QHash>
#include <QThread>
#include <atomic>
#include <cstdlib>
#include <libusb.h>
#include <rtl-sdr.h>

namespace sdrint::device {

QString DongleInfo::displayName() const
{
    QString n = product.isEmpty() ? name : product;
    if (!serial.isEmpty())
        n += QStringLiteral(" (SN %1)").arg(serial);
    return n;
}

namespace {

QString usbPath(libusb_device* dev)
{
    uint8_t ports[8];
    const int n = libusb_get_port_numbers(dev, ports, 8);
    QString p = QStringLiteral("%1").arg(libusb_get_bus_number(dev));
    for (int i = 0; i < n; ++i)
        p += (i == 0 ? QStringLiteral("-") : QStringLiteral(".")) + QString::number(ports[i]);
    return p;
}

QString usbString(libusb_device_handle* h, uint8_t idx)
{
    if (!idx)
        return {};
    unsigned char buf[256];
    const int r = libusb_get_string_descriptor_ascii(h, idx, buf, sizeof buf);
    if (r <= 0)
        return {};
    return QString::fromLatin1(reinterpret_cast<const char*>(buf), r).trimmed();
}

QString speedName(int speed)
{
    switch (speed) {
    case LIBUSB_SPEED_LOW: return QStringLiteral("USB 1.0 Low-Speed");
    case LIBUSB_SPEED_FULL: return QStringLiteral("USB 1.1 Full-Speed");
    case LIBUSB_SPEED_HIGH: return QStringLiteral("USB 2.0 High-Speed");
    case LIBUSB_SPEED_SUPER: return QStringLiteral("USB 3 SuperSpeed");
    default: return speed > LIBUSB_SPEED_SUPER ? QStringLiteral("USB 3 SuperSpeed+") : QString();
    }
}

QString tunerName(rtlsdr_tuner t)
{
    switch (t) {
    case RTLSDR_TUNER_E4000: return QStringLiteral("Elonics E4000");
    case RTLSDR_TUNER_FC0012: return QStringLiteral("Fitipower FC0012");
    case RTLSDR_TUNER_FC0013: return QStringLiteral("Fitipower FC0013");
    case RTLSDR_TUNER_FC2580: return QStringLiteral("FCI FC2580");
    case RTLSDR_TUNER_R820T: return QStringLiteral("Rafael Micro R820T/R860");
    case RTLSDR_TUNER_R828D: return QStringLiteral("Rafael Micro R828D");
    default: return QString();
    }
}

} // namespace

// Turns a libusb / librtlsdr error from opening a dongle into advice.
QString RtlSdrBackend::openProblem(int r)
{
    switch (r) {
    case LIBUSB_ERROR_ACCESS:
#if defined(Q_OS_LINUX)
        return QStringLiteral("permission denied: sdrint may not open this USB device. The sdrint .deb / .rpm "
                              "package installs the udev rule that allows it; built from source, install "
                              "packaging/linux/60-sdrint-rtlsdr.rules as described in the README.");
#elif defined(Q_OS_WIN)
        return QStringLiteral("access denied: the dongle needs the WinUSB driver. Install it once with Zadig "
                              "(see the README), then unplug the dongle and plug it in again.");
#else
        return QStringLiteral("permission denied: another program may be holding the dongle. Close it and plug "
                              "the dongle in again.");
#endif
    case LIBUSB_ERROR_BUSY:
        return QStringLiteral("in use by another program (rtl_tcp, rtl_433, dump1090, readsb, gqrx, SDR++, ...). "
                              "Stop that program, or give it another dongle.");
    case LIBUSB_ERROR_NO_DEVICE:
        return QStringLiteral("disconnected while it was being checked");
    case 0:
        return QStringLiteral("the kernel's DVB-T driver holds it and could not be detached. Blacklist "
                              "dvb_usb_rtl28xxu (the sdrint .deb / .rpm package does) and plug the dongle in again.");
    default:
        return QStringLiteral("does not respond (error %1). Unplug it and plug it in again, or try another USB port, "
                              "cable or a powered USB hub.").arg(r);
    }
}

namespace {

class RtlSdrHandle : public DeviceHandle {
public:
    RtlSdrHandle(RtlSdrBackend* backend, rtlsdr_dev_t* dev, QString path)
        : m_backend(backend), m_dev(dev), m_path(std::move(path))
    {
    }
    ~RtlSdrHandle() override { m_backend->closeDevice(m_dev, m_path, !m_bad.load()); }

    bool configure(const TuneConfig& c, QString* error) override
    {
        auto fail = [&](const char* what, int r) {
            if (error)
                *error = QStringLiteral("%1 failed (%2)").arg(QLatin1String(what)).arg(r);
            return false;
        };
        m_bad.store(true);   // until it is done: a dongle that fails here is not kept open
        int r = rtlsdr_set_sample_rate(m_dev, c.sampleRate);
        if (r < 0)
            return fail("Setting the sample rate", r);
        if (c.ppm != 0) {
            r = rtlsdr_set_freq_correction(m_dev, c.ppm);
            if (r < 0 && r != -2)   // -2: unchanged
                return fail("Setting the PPM correction", r);
        }
        r = rtlsdr_set_center_freq(m_dev, c.centerHz);
        if (r < 0)
            return fail("Tuning", r);
        if (c.gainTenthsDb < 0) {
            rtlsdr_set_tuner_gain_mode(m_dev, 0);
        } else {
            rtlsdr_set_tuner_gain_mode(m_dev, 1);
            int gains[64];
            const int n = rtlsdr_get_tuner_gains(m_dev, gains);
            int best = c.gainTenthsDb;
            if (n > 0 && n <= 64) {
                best = gains[0];
                for (int i = 1; i < n; ++i)
                    if (std::abs(gains[i] - c.gainTenthsDb) < std::abs(best - c.gainTenthsDb))
                        best = gains[i];
            }
            rtlsdr_set_tuner_gain(m_dev, best);
        }
        rtlsdr_set_agc_mode(m_dev, 0);
        // 25 USB transfers per second keep the display smooth; 50 at the wide rates, where sweeps retune often
        m_bufLen = std::max<uint32_t>(16384, ((c.sampleRate * 2 / (c.sampleRate >= 1500000 ? 50 : 25)) + 511) / 512 * 512);
        if (rtlsdr_reset_buffer(m_dev) < 0)
            return fail("Resetting the USB buffer", -1);
        m_bad.store(false);
        return true;
    }

    int readAsync(const SampleCallback& cb) override
    {
        m_cb = &cb;
        if (m_cancelled.load())
            return 0;
        const int r = rtlsdr_read_async(m_dev, &RtlSdrHandle::trampoline, this, 32, m_bufLen);
        m_cb = nullptr;
        if (m_cancelled.load() && !m_bad.load())
            return 0;
        m_bad.store(true);
        return r < 0 ? r : -1;   // ended without being cancelled: device lost
    }

    void forceRelease() override
    {
        m_bad.store(true);   // stuck: closed afterwards, never parked
        m_cancelled.store(true);
        // librtlsdr keeps its libusb handle private; struct rtlsdr_dev in the
        // vendored librtlsdr.c starts with these two members.
        struct DevPrefix {
            libusb_context* ctx;
            libusb_device_handle* devh;
        };
        if (auto* h = reinterpret_cast<DevPrefix*>(m_dev)->devh)
            libusb_reset_device(h);   // pending transfers fail, the read loop ends
        rtlsdr_cancel_async(m_dev);
    }

    void cancel() override
    {
        m_cancelled.store(true);
        rtlsdr_cancel_async(m_dev);
    }

    bool setCenterFrequency(uint32_t hz) override
    {
        // librtlsdr allows this during rtlsdr_read_async (rtl_fm scans this way)
        return !m_cancelled.load() && rtlsdr_set_center_freq(m_dev, hz) == 0;
    }

private:
    static void trampoline(unsigned char* buf, uint32_t len, void* ctx)
    {
        auto* self = static_cast<RtlSdrHandle*>(ctx);
        if (self->m_cancelled.load(std::memory_order_relaxed)) {
            // a cancel that arrived before the read started takes effect here
            rtlsdr_cancel_async(self->m_dev);
            return;
        }
        if (self->m_cb)
            (*self->m_cb)(buf, len);
    }

    RtlSdrBackend* m_backend;
    rtlsdr_dev_t* m_dev;
    QString m_path;
    uint32_t m_bufLen = 262144;
    const SampleCallback* m_cb = nullptr;
    std::atomic<bool> m_cancelled{false};
    std::atomic<bool> m_bad{false};   // stalled, lost or not configured: close it
};

} // namespace

RtlSdrBackend::RtlSdrBackend()
{
    if (libusb_init(&m_ctx) != 0)
        m_ctx = nullptr;
    m_reaper = std::thread([this] {
        QMutexLocker lock(&m_mutex);
        while (!m_quit) {
            m_reaperWake.wait_for(m_mutex, std::chrono::milliseconds(500));
            closeExpiredLocked(false);
        }
    });
}

RtlSdrBackend::~RtlSdrBackend()
{
    {
        QMutexLocker lock(&m_mutex);
        m_quit = true;
        m_reaperWake.notify_all();
    }
    m_reaper.join();
    {
        QMutexLocker lock(&m_mutex);
        closeExpiredLocked(true);
    }
    if (m_ctx)
        libusb_exit(m_ctx);
}

void RtlSdrBackend::closeDevice(rtlsdr_dev_t* dev, const QString& path, bool park)
{
    // close and un-mark atomically, so the 2 s device scan never probes a
    // dongle that is half-closed
    QMutexLocker lock(&m_mutex);
    if (park && !m_quit) {
        m_parked.insert(path, Parked{dev, QDateTime::currentMSecsSinceEpoch() + kParkMs});
        return;   // stays in m_busyPaths
    }
    rtlsdr_close(dev);
    m_busyPaths.remove(path);
}

void RtlSdrBackend::closeExpiredLocked(bool all)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = m_parked.begin(); it != m_parked.end();) {
        if (all || now >= it->until) {
            rtlsdr_close(it->dev);
            m_busyPaths.remove(it.key());
            it = m_parked.erase(it);
        } else {
            ++it;
        }
    }
}

void RtlSdrBackend::markBusy(const QString& path, bool busy)
{
    QMutexLocker lock(&m_mutex);
    if (busy)
        m_busyPaths.insert(path);
    else
        m_busyPaths.remove(path);
}

QList<DongleInfo> RtlSdrBackend::enumerate()
{
    QMutexLocker lock(&m_mutex);
    return enumerateLocked();
}

QList<DongleInfo> RtlSdrBackend::enumerateLocked()
{
    QList<DongleInfo> out, others;
    if (!m_ctx)
        return out;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(m_ctx, &list);
    if (n < 0)
        return out;
    int rtlIndex = 0;
    QHash<QString, int> serialCount;
    QStringList pathOf;
    QSet<QString> seen;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (ssize_t i = 0; i < n; ++i) {
        libusb_device* dev = list[i];
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(dev, &d) != 0)
            continue;
        const QString path = usbPath(dev);
        const KnownUsbId* known = findKnownId(d.idVendor, d.idProduct);
        if (!known) {
            // another kind of SDR: listed, never used
            if (const KnownUsbId* other = findOtherSdr(d.idVendor, d.idProduct)) {
                DongleInfo info;
                info.id = QStringLiteral("usb:") + path;
                info.vid = d.idVendor;
                info.pid = d.idProduct;
                info.name = QString::fromLatin1(other->name);
                info.usbPath = path;
                info.usbSpeed = speedName(libusb_get_device_speed(dev));
                info.supported = false;
                info.openable = false;
                info.problem = QStringLiteral("%1 is not supported: sdrint works with RTL-SDR (RTL2832U) dongles only.")
                                   .arg(info.name);
                others.append(info);
            }
            continue;
        }
        DongleInfo info;
        info.index = rtlIndex++;
        info.vid = d.idVendor;
        info.pid = d.idProduct;
        info.name = QString::fromLatin1(known->name);
        info.id = QStringLiteral("usb:") + path;
        info.usbPath = path;
        const int speed = libusb_get_device_speed(dev);
        info.usbSpeed = speedName(speed);
        if (speed != LIBUSB_SPEED_UNKNOWN && speed < LIBUSB_SPEED_HIGH)
            info.warning = QStringLiteral("connected at %1, which is too slow for it: samples will be lost. "
                                          "Use a USB 2.0 or USB 3 port, or another hub.").arg(info.usbSpeed);
        pathOf.append(path);
        seen.insert(path);
        if (m_busyPaths.contains(path)) {
            if (m_cache.contains(path)) {
                const DongleInfo& c = m_cache[path];
                info.manufacturer = c.manufacturer;
                info.product = c.product;
                info.serial = c.serial;
                info.tuner = c.tuner;
            }
            info.openable = true;
            info.inUse = !m_parked.contains(path);   // a parked one is free to open
        } else {
            libusb_device_handle* h = nullptr;
            const int r = libusb_open(dev, &h);
            if (r == 0) {
                info.manufacturer = usbString(h, d.iManufacturer);
                info.product = usbString(h, d.iProduct);
                info.serial = usbString(h, d.iSerialNumber);
                libusb_close(h);
                info.openable = true;
            } else {
                info.openable = false;
                info.problem = openProblem(r);
            }
            if (info.openable) {
                // Open it fully once (and again a while after a failure):
                // finds dongles held by other programs, and broken ones.
                Probe& p = m_probes[path];
                const bool stale = p.time == 0 || p.serial != info.serial || (!p.problem.isEmpty() && now - p.time > 15000);
                if (stale) {
                    p = probe(info.index);
                    p.serial = info.serial;
                    p.time = now;
                }
                info.tuner = p.tuner;
                if (!p.problem.isEmpty()) {
                    info.openable = false;
                    info.problem = p.problem;
                }
            }
        }
        m_cache.insert(path, info);
        if (!info.serial.isEmpty())
            serialCount[info.serial]++;
        out.append(info);
    }
    libusb_free_device_list(list, 1);
    // forget dongles that were unplugged: a replugged one is probed again
    for (auto it = m_probes.begin(); it != m_probes.end();)
        it = seen.contains(it.key()) ? std::next(it) : m_probes.erase(it);
    // prefer serial numbers as ids when they are unique (survive moving ports)
    m_pathById.clear();
    for (int i = 0; i < out.size(); ++i) {
        DongleInfo& info = out[i];
        if (!info.serial.isEmpty() && serialCount.value(info.serial) == 1)
            info.id = QStringLiteral("sn:") + info.serial;
        m_pathById.insert(info.id, pathOf.value(i));
    }
    out.append(others);
    return out;
}

RtlSdrBackend::Probe RtlSdrBackend::probe(int index)
{
    Probe p;
    rtlsdr_dev_t* dev = nullptr;
    int r = 0;
    // A dongle that was just plugged in, or just let go by another program
    // (a restart), can be busy for a moment: only a lasting failure counts.
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0)
            QThread::msleep(400);
        r = rtlsdr_open(&dev, uint32_t(index));
        if (r >= 0 && dev)
            break;
        dev = nullptr;
        if (r == LIBUSB_ERROR_NO_DEVICE)
            break;
    }
    if (!dev) {
        p.problem = openProblem(r);
        return p;
    }
    p.tuner = tunerName(rtlsdr_get_tuner_type(dev));
    if (p.tuner.isEmpty())
        p.problem = QStringLiteral("no supported tuner chip answered. The dongle may be faulty, not get enough power "
                                   "(try a powered USB hub), or be a DVB-T stick with an unsupported tuner.");
    rtlsdr_close(dev);
    return p;
}

std::unique_ptr<DeviceHandle> RtlSdrBackend::open(const QString& id, QString* error)
{
    // Hold the lock from the scan to marking the device busy, so the periodic
    // device scan can never probe (and thereby block) a dongle being opened.
    QMutexLocker lock(&m_mutex);
    const QList<DongleInfo> all = enumerateLocked();
    const DongleInfo* found = nullptr;
    for (const DongleInfo& d : all)
        if (d.id == id)
            found = &d;
    if (!found) {
        if (error)
            *error = QStringLiteral("The dongle is not connected");
        return nullptr;
    }
    if (found->inUse) {
        if (error)
            *error = QStringLiteral("The dongle is still busy");
        return nullptr;
    }
    if (!found->openable) {
        if (error)
            *error = QStringLiteral("%1: %2").arg(found->displayName(), found->problem);
        return nullptr;
    }
    const QString parkedPath = m_pathById.value(found->id);
    if (m_parked.contains(parkedPath))   // still open from the last stream: take it as it is
        return std::make_unique<RtlSdrHandle>(this, m_parked.take(parkedPath).dev, parkedPath);
    rtlsdr_dev_t* dev = nullptr;
    const int r = rtlsdr_open(&dev, uint32_t(found->index));
    if (r < 0 || !dev) {
        if (error)
            *error = QStringLiteral("%1: %2").arg(found->displayName(), openProblem(r));
        // check it again on the next scan, so the dongle list shows it too
        m_probes.remove(m_pathById.value(found->id));
        return nullptr;
    }
    const QString path = m_pathById.value(found->id);
    m_busyPaths.insert(path);
    return std::make_unique<RtlSdrHandle>(this, dev, path);
}

} // namespace sdrint::device
