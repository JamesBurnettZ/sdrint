// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// C++ port of rtl_433's baseband.c, pulse_detect.c, pulse_detect_fsk.c and the
// dispatch in r_api.c (GPL-2.0-or-later, see rtl433.h for the original
// copyright notices). The algorithms and constants are kept identical so the
// decoders see the same pulse timings as in rtl_433.
#include "decode/rtl433.h"

extern "C" {
#include "bitbuffer.h"
#include "data.h"
#include "pulse_data.h"
#include "pulse_slicer.h"
#include "r_device.h"
#include "sdrint_rtl433.h"
}

#include <QMutex>
#include <QStringList>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace sdrint::decode {

namespace {
// OOK adaptive level estimator constants
constexpr int kOokEstHighRatio = 64;    // slowness of the high level estimator
constexpr int kOokEstLowRatio = 1024;   // slowness of the low (noise) level estimator

// FSK estimator constants
constexpr int kFskDefaultFmDelta = 6000;
constexpr int kFskEstSlow = 64;
constexpr int kFskEstFast = 16;

constexpr float kMinLevelDb = -12.1442f;   // rtl_433's defaults
constexpr float kMinSnrDb = 9.0f;

constexpr int fix(double x, int bits) { return int(x * double(1LL << bits)); }
float magToDb(float x) { return 20.0f * (x > 0 ? std::log10(x) : 0.0f) - 84.2884f; }   // 16384: 0 dB
int dbToMag(float db) { return int(std::pow(10.0f, (db + 84.2884f) / 20.0f)); }

int32_t angleOf(int64_t y, int64_t x)
{
    constexpr int64_t kPi4 = INT32_MAX / 4, k3Pi4 = 3LL * INT32_MAX / 4;
    const int64_t absY = std::abs(y);
    const int64_t denom = std::max<int64_t>(1, absY + std::abs(x));
    const int64_t angle = x >= 0 ? kPi4 - kPi4 * (x - absY) / denom : k3Pi4 - kPi4 * (x + absY) / denom;
    return int32_t(y < 0 ? -angle : angle);
}

// Some of the device decoders remember things in static variables, and every
// signal that is open has its own thread.
QMutex& deviceMutex()
{
    static QMutex m;
    return m;
}

// ---------------------------------------------------------------- Baseband

// Magnitude and frequency of 16 bit I/Q, both low-pass filtered.
class Baseband {
public:
    float magnitude(const int16_t* iq, uint16_t* out, size_t n) const
    {
        quint64 sum = 0;
        for (size_t i = 0; i < n; ++i) {
            const uint32_t x = uint32_t(std::abs(int(iq[2 * i]))), y = uint32_t(std::abs(int(iq[2 * i + 1])));
            out[i] = uint16_t((122 * std::max(x, y) + 51 * std::min(x, y)) >> 8);   // full scale 16384
            sum += out[i];
        }
        return n > 0 && sum >= n ? magToDb(float(sum) / float(n)) : magToDb(1);
    }

    void lowPass(const uint16_t* x, int16_t* y, size_t n)
    {
        // [b,a] = butter(1, 0.0480) - prescaled by 1/2
        static const int a1 = fix(0.85408, 15) >> 1, b0 = fix(0.07296, 15) >> 1;
        for (size_t i = 0; i < n; ++i) {
            m_lpY = int16_t((a1 * m_lpY + b0 * (int(x[i]) + m_lpX)) >> 14);
            m_lpX = x[i];
            y[i] = m_lpY;
        }
    }

    void setFm(float cutoff)
    {
        const double ita = 1.0 / std::tan(M_PI_2 * double(cutoff));
        const double gain = 1.0 / (1.0 + ita);
        m_a1 = fix((ita - 1.0) * gain, 30);
        m_b0 = fix(gain, 30);
    }

    void frequency(const int16_t* iq, int16_t* out, size_t n)
    {
        for (size_t i = 0; i < n; ++i) {
            const int64_t r = iq[2 * i], q = iq[2 * i + 1];
            const int32_t f = angleOf(q * m_r - r * m_q, r * m_r + q * m_q);
            m_r = r;
            m_q = q;
            m_fY = int32_t((m_a1 * m_fY + m_b0 * (int64_t(f) + m_fX)) >> 30);
            m_fX = f;
            out[i] = int16_t(m_fY >> 16);
        }
    }

private:
    int m_lpX = 0;
    int16_t m_lpY = 0;
    int64_t m_a1 = 0, m_b0 = 0, m_r = 0, m_q = 0;
    int32_t m_fX = 0, m_fY = 0;
};

// Adaptive OOK detector with the FSK detector running during the first pulse.
class PulseDetector {
public:
    enum Package { NoPackage, OokPackage, FskPackage };

    PulseDetector();
    void setLevels(float minHighLevelDb, float highLowRatioDb);
    // Stateful; call repeatedly with the same buffers until it returns NoPackage.
    Package detect(const int16_t* envelope, const int16_t* fm, int len, uint32_t sampleRate,
                   uint64_t sampleOffset, pulse_data_t* pulses, pulse_data_t* fskPulses, bool classicFsk);

private:
    struct Fsk {
        unsigned pulseLength = 0;
        enum { Init, High, Low, Error } state = Init;
        int f1 = 0, f2 = 0;
        int16_t varMax = INT16_MIN, varMin = INT16_MAX;
        int skip = 40;
    };
    void fskInit();
    void fskClassic(int16_t fm, pulse_data_t* p);
    void fskWrapUp(pulse_data_t* p);
    void fskMinMax(int16_t fm, pulse_data_t* p);

    int m_minHigh = 0;
    int m_highLowRatio = 3;
    enum { Idle, Pulse, GapStart, Gap } m_state = Idle;
    int m_pulseLength = 0;
    int m_maxPulse = 0;
    int m_dataCounter = 0;
    int m_leadIn = 0;
    int m_lowEst = 0;
    int m_highEst = 0;
    Fsk m_fsk;
};

// ---------------------------------------------------------------- PulseDetector

PulseDetector::PulseDetector()
{
    setLevels(kMinLevelDb, kMinSnrDb);
}

void PulseDetector::setLevels(float minHighLevelDb, float highLowRatioDb)
{
    m_minHigh = dbToMag(minHighLevelDb);
    m_highLowRatio = int(0.5 + std::pow(10.0f, highLowRatioDb / 20.0f));
}

void PulseDetector::fskInit()
{
    m_fsk = Fsk{};
}

void PulseDetector::fskClassic(int16_t fm, pulse_data_t* p)
{
    Fsk& s = m_fsk;
    const int d1 = std::abs(fm - s.f1);
    const int d2 = std::abs(fm - s.f2);
    s.pulseLength += 1;
    switch (s.state) {
    case Fsk::Init:
        if (s.pulseLength < PD_MIN_PULSE_SAMPLES) {
            s.f1 = s.f1 / 2 + fm / 2;
        } else if (d1 > kFskDefaultFmDelta / 2) {
            if (fm > s.f1) {   // initial frequency was low (gap)
                s.state = Fsk::High;
                s.f2 = s.f1;
                s.f1 = fm;
                p->pulse[0] = 0;
                p->gap[0] = int(s.pulseLength);
                p->num_pulses += 1;
                s.pulseLength = 0;
            } else {           // initial frequency was high (pulse)
                s.state = Fsk::Low;
                s.f2 = fm;
                p->pulse[0] = int(s.pulseLength);
                s.pulseLength = 0;
            }
        } else {
            s.f1 += fm / kFskEstFast - s.f1 / kFskEstFast;
        }
        break;
    case Fsk::High:
        if (d1 > d2) {
            s.state = Fsk::Low;
            if (s.pulseLength >= PD_MIN_PULSE_SAMPLES) {
                p->pulse[p->num_pulses] = int(s.pulseLength);
                s.pulseLength = 0;
            } else {   // rewind to the last gap
                s.pulseLength += unsigned(p->gap[p->num_pulses - 1]);
                p->num_pulses -= 1;
                if (p->num_pulses == 0 && p->pulse[0] == 0) {
                    s.f1 = s.f2;
                    s.state = Fsk::Init;
                }
            }
        } else if (fm > s.f1) {
            s.f1 += fm / kFskEstFast - s.f1 / kFskEstFast;
        } else {
            s.f1 += fm / kFskEstSlow - s.f1 / kFskEstSlow;
        }
        break;
    case Fsk::Low:
        if (d2 > d1) {
            s.state = Fsk::High;
            if (s.pulseLength >= PD_MIN_PULSE_SAMPLES) {
                p->gap[p->num_pulses] = int(s.pulseLength);
                p->num_pulses += 1;
                s.pulseLength = 0;
                if (p->num_pulses >= PD_MAX_PULSES)
                    pulse_data_shift(p);
            } else {   // rewind to the last pulse
                s.pulseLength += unsigned(p->pulse[p->num_pulses]);
                if (p->num_pulses == 0)
                    s.state = Fsk::Init;
            }
        } else if (fm < s.f2) {
            s.f2 += fm / kFskEstFast - s.f2 / kFskEstFast;
        } else {
            s.f2 += fm / kFskEstSlow - s.f2 / kFskEstSlow;
        }
        break;
    case Fsk::Error:
        break;
    }
}

void PulseDetector::fskWrapUp(pulse_data_t* p)
{
    if (p->num_pulses < PD_MAX_PULSES) {
        m_fsk.pulseLength += 1;
        if (m_fsk.state == Fsk::High) {
            p->pulse[p->num_pulses] = int(m_fsk.pulseLength);
            p->gap[p->num_pulses] = 0;
        } else {
            p->gap[p->num_pulses] = int(m_fsk.pulseLength);
        }
        p->num_pulses += 1;
    }
}

void PulseDetector::fskMinMax(int16_t fm, pulse_data_t* p)
{
    Fsk& s = m_fsk;
    if (!s.skip) {
        s.varMax = std::max(fm, s.varMax);
        s.varMin = std::min(fm, s.varMin);
        const int16_t mid = int16_t((s.varMax + s.varMin) / 2);
        if (fm > mid)
            s.varMax = int16_t(s.varMax - 10);
        if (fm < mid)
            s.varMin = int16_t(s.varMin + 10);
        s.pulseLength += 1;
        switch (s.state) {
        case Fsk::Init:
            s.state = fm > mid ? Fsk::High : Fsk::Low;
            break;
        case Fsk::High:
            if (fm < mid) {
                s.state = Fsk::Low;
                p->pulse[p->num_pulses] = int(s.pulseLength);
                s.pulseLength = 0;
            }
            s.f2 += fm / kFskEstSlow - s.f2 / kFskEstSlow;
            break;
        case Fsk::Low:
            if (fm > mid) {
                s.state = Fsk::High;
                p->gap[p->num_pulses] = int(s.pulseLength);
                p->num_pulses += 1;
                s.pulseLength = 0;
                if (p->num_pulses >= PD_MAX_PULSES)
                    pulse_data_shift(p);
            }
            s.f1 += fm / kFskEstSlow - s.f1 / kFskEstSlow;
            break;
        case Fsk::Error:
            break;
        }
    }
    if (s.skip > 0)
        s.skip -= 1;
}

PulseDetector::Package PulseDetector::detect(const int16_t* env, const int16_t* fm, int len, uint32_t sampleRate,
                                  uint64_t sampleOffset, pulse_data_t* pulses, pulse_data_t* fsk, bool classicFsk)
{
    const int samplesPerMs = int(sampleRate / 1000);
    const int maxHigh = 16384;   // full scale
    m_highEst = std::max(m_highEst, m_minHigh);
    if (m_dataCounter == 0) {   // age the pulse data on a fresh buffer
        pulses->start_ago += unsigned(len);
        fsk->start_ago += unsigned(len);
    }
    bool eopOnSpurious = false;
    auto fskStep = [&](int16_t f) {
        if (classicFsk)
            fskClassic(f, fsk);
        else
            fskMinMax(f, fsk);
    };

    while (m_dataCounter < len) {
        const int16_t am = env[m_dataCounter];
        const int16_t threshold = int16_t((m_lowEst + std::min(m_highEst, maxHigh)) / 2);
        const int16_t hyst = int16_t(threshold / 8);

        switch (m_state) {
        case Idle:
            if (am > threshold + hyst && m_leadIn > kOokEstLowRatio) {
                pulse_data_clear(pulses);
                pulse_data_clear(fsk);
                pulses->sample_rate = sampleRate;
                fsk->sample_rate = sampleRate;
                pulses->offset = sampleOffset + uint64_t(m_dataCounter);
                fsk->offset = sampleOffset + uint64_t(m_dataCounter);
                pulses->start_ago = unsigned(len - m_dataCounter);
                fsk->start_ago = unsigned(len - m_dataCounter);
                m_pulseLength = 0;
                m_maxPulse = 0;
                fskInit();
                m_state = Pulse;
            } else {   // still idle: track the noise level
                const int lowDelta = am - m_lowEst;
                m_lowEst += lowDelta / kOokEstLowRatio;
                m_lowEst += lowDelta > 0 ? 1 : -1;
                m_highEst = std::max(m_highLowRatio * m_lowEst, m_minHigh);
                if (m_leadIn <= kOokEstLowRatio)
                    m_leadIn += 1;
            }
            break;
        case Pulse:
            m_pulseLength += 1;
            if (am < threshold - hyst) {   // gap?
                if (m_pulseLength < PD_MIN_PULSE_SAMPLES) {   // spurious short pulse
                    if (pulses->num_pulses <= 1) {
                        m_state = Idle;
                    } else {
                        eopOnSpurious = true;
                        m_state = Gap;
                    }
                } else {
                    pulses->pulse[pulses->num_pulses] = m_pulseLength;
                    m_maxPulse = std::max(m_pulseLength, m_maxPulse);
                    m_pulseLength = 0;
                    m_state = GapStart;
                }
            } else {
                m_highEst += am / kOokEstHighRatio - m_highEst / kOokEstHighRatio;
                m_highEst = std::max(m_highEst, m_minHigh);
                pulses->fsk_f1_est += fm[m_dataCounter] / kOokEstHighRatio - pulses->fsk_f1_est / kOokEstHighRatio;
            }
            if (pulses->num_pulses == 0)
                fskStep(fm[m_dataCounter]);
            break;
        case GapStart:
            m_pulseLength += 1;
            if (am > threshold + hyst) {   // spurious short gap
                m_pulseLength += pulses->pulse[pulses->num_pulses];
                m_state = Pulse;
            } else if (m_pulseLength >= PD_MIN_PULSE_SAMPLES) {
                m_state = Gap;
                if (fsk->num_pulses > PD_MIN_PULSES) {   // FSK package
                    if (classicFsk)
                        fskWrapUp(fsk);
                    fsk->fsk_f1_est = m_fsk.f1;
                    fsk->fsk_f2_est = m_fsk.f2;
                    fsk->ook_low_estimate = m_lowEst;
                    fsk->ook_high_estimate = m_highEst;
                    pulses->end_ago = unsigned(len - m_dataCounter);
                    fsk->end_ago = unsigned(len - m_dataCounter);
                    m_state = Idle;
                    return FskPackage;
                }
            }
            if (pulses->num_pulses == 0)
                fskStep(fm[m_dataCounter]);
            break;
        case Gap:
            m_pulseLength += 1;
            if (am > threshold + hyst) {   // new pulse
                pulses->gap[pulses->num_pulses] = m_pulseLength;
                pulses->num_pulses += 1;
                if (pulses->num_pulses >= PD_MAX_PULSES) {
                    m_state = Idle;
                    pulses->ook_low_estimate = m_lowEst;
                    pulses->ook_high_estimate = m_highEst;
                    pulses->end_ago = unsigned(len - m_dataCounter);
                    return OokPackage;
                }
                m_pulseLength = 0;
                m_state = Pulse;
            }
            if (eopOnSpurious
                || (m_pulseLength > PD_MAX_GAP_RATIO * m_maxPulse && m_pulseLength > PD_MIN_GAP_MS * samplesPerMs)
                || m_pulseLength > PD_MAX_GAP_MS * samplesPerMs) {
                pulses->gap[pulses->num_pulses] = m_pulseLength;
                pulses->num_pulses += 1;
                m_state = Idle;
                pulses->ook_low_estimate = m_lowEst;
                pulses->ook_high_estimate = m_highEst;
                pulses->end_ago = unsigned(len - m_dataCounter);
                return OokPackage;
            }
            break;
        }
        m_dataCounter += 1;
    }
    m_dataCounter = 0;
    return NoPackage;
}

// ---------------------------------------------------------------- the devices

QString number(double v)   // as rtl_433 writes them
{
    if (std::abs(v) > 1e7 || (v != 0 && std::abs(v) < 1e-4))
        return QString::number(v, 'g', 6);
    QString s = QString::number(v, 'f', 5);
    while (s.endsWith(QLatin1Char('0')) && !s.endsWith(QLatin1String(".0")))
        s.chop(1);
    return s;
}

QStringList fields(const data_t* data);

QString arrayText(const data_array_t* a)
{
    QStringList out;
    for (int i = 0; i < a->num_values; ++i) {
        switch (a->type) {
        case DATA_INT: out << QString::number(static_cast<const int*>(a->values)[i]); break;
        case DATA_DOUBLE: out << number(static_cast<const double*>(a->values)[i]); break;
        case DATA_STRING: out << QString::fromUtf8(static_cast<char* const*>(a->values)[i]); break;
        case DATA_DATA: out << fields(static_cast<data_t* const*>(a->values)[i]).join(QLatin1Char(',')); break;
        case DATA_ARRAY: out << arrayText(static_cast<data_array_t* const*>(a->values)[i]); break;
        default: break;
        }
    }
    return out.join(QLatin1Char(','));
}

QStringList fields(const data_t* data)
{
    QStringList out;
    for (const data_t* d = data; d; d = d->next) {
        const QString key = QString::fromUtf8(d->key);
        switch (d->type) {
        case DATA_INT: out << QStringLiteral("%1=%2").arg(key).arg(d->value.v_int); break;
        case DATA_DOUBLE: out << key + QLatin1Char('=') + number(d->value.v_dbl); break;
        case DATA_STRING: out << key + QLatin1Char('=') + QString::fromUtf8(static_cast<const char*>(d->value.v_ptr)); break;
        case DATA_DATA: out << fields(static_cast<const data_t*>(d->value.v_ptr)); break;
        case DATA_ARRAY: out << key + QLatin1Char('=') + arrayText(static_cast<const data_array_t*>(d->value.v_ptr)); break;
        default: break;
        }
    }
    return out;
}

// All the device decoders that rtl_433 has on by default, as private copies.
class Devices {
public:
    explicit Devices(Rtl433* owner)
    {
        const QMutexLocker lock(&deviceMutex());
        for (int i = 0; i < sdrint_rtl433_device_count(); ++i) {
            const r_device* known = sdrint_rtl433_device(i);
            if (!known || known->disabled > 0)
                continue;
            r_device* d = nullptr;
            if (known->create_fn)
                d = known->create_fn(nullptr);
            else if ((d = static_cast<r_device*>(std::malloc(sizeof(r_device)))))
                *d = *known;
            if (!d)
                continue;
            d->protocol_num = unsigned(i + 1);
            d->verbose = 0;
            d->verbose_bits = 0;
            d->log_fn = [](r_device*, int, data_t* data) { data_free(data); };
            d->output_fn = &Devices::output;
            d->output_ctx = owner;
            m_devices.push_back(d);
        }
    }
    ~Devices()
    {
        for (r_device* d : m_devices) {
            std::free(d->decode_ctx);
            std::free(d);
        }
    }
    Devices(const Devices&) = delete;
    Devices& operator=(const Devices&) = delete;

    // Runs the decoders of each priority; stops once one has found something.
    void run(const pulse_data_t* p, bool fsk)
    {
        const QMutexLocker lock(&deviceMutex());
        int events = 0;
        unsigned next = 0;
        for (unsigned priority = 0; !events && priority < UINT_MAX; priority = next) {
            next = UINT_MAX;
            for (r_device* d : m_devices) {
                if (d->priority > priority && d->priority < next)
                    next = d->priority;
                if (d->priority == priority)
                    events += slice(p, d, fsk);
            }
        }
    }

private:
    static int slice(const pulse_data_t* p, r_device* d, bool fsk)
    {
        if (fsk) {
            switch (d->modulation) {
            case FSK_PULSE_PCM: return pulse_slicer_pcm(p, d);
            case FSK_PULSE_PWM: return pulse_slicer_pwm(p, d);
            case FSK_PULSE_MANCHESTER_ZEROBIT: return pulse_slicer_manchester_zerobit(p, d);
            default: return 0;
            }
        }
        switch (d->modulation) {
        case OOK_PULSE_PCM: return pulse_slicer_pcm(p, d);
        case OOK_PULSE_PPM: return pulse_slicer_ppm(p, d);
        case OOK_PULSE_PWM: return pulse_slicer_pwm(p, d);
        case OOK_PULSE_MANCHESTER_ZEROBIT: return pulse_slicer_manchester_zerobit(p, d);
        case OOK_PULSE_PIWM_RAW: return pulse_slicer_piwm_raw(p, d);
        case OOK_PULSE_PIWM_DC: return pulse_slicer_piwm_dc(p, d);
        case OOK_PULSE_DMC: return pulse_slicer_dmc(p, d);
        case OOK_PULSE_PWM_OSV1: return pulse_slicer_osv1(p, d);
        case OOK_PULSE_NRZS: return pulse_slicer_nrzs(p, d);
        default: return 0;
        }
    }

    static void output(r_device* d, data_t* data)
    {
        QString model;
        QStringList parts;
        for (const QString& f : fields(data)) {
            if (f.startsWith(QLatin1String("model=")))
                model = f.mid(6);
            else
                parts << f;
        }
        data_free(data);
        if (!model.isEmpty())
            static_cast<Rtl433*>(d->output_ctx)->found(model, parts.join(QLatin1Char(' ')));
    }

    std::vector<r_device*> m_devices;
};

} // namespace

// ---------------------------------------------------------------- Rtl433

struct Rtl433::Core {
    explicit Core(Rtl433* owner) : devices(owner) {}
    Baseband baseband;
    PulseDetector detector;
    Devices devices;
    pulse_data_t ook = {}, fsk = {};
    std::vector<int16_t> iq, magnitude, frequency;
    std::vector<uint16_t> raw;
    float noiseDb = kMinLevelDb - 3.0f, levelDb = kMinLevelDb;
};

Rtl433::Rtl433() = default;
Rtl433::~Rtl433() = default;

void Rtl433::configure(double rate, double centerHz, Report r)
{
    m_report = std::move(r);
    m_rate = rate;
    m_classicFsk = centerHz <= 800e6;
    m_samples = 0;
    m_said.clear();
    if (!m_core)
        return;   // made when there are samples
    m_core->baseband = Baseband();
    m_core->baseband.setFm(m_classicFsk ? 0.1f : 0.2f);
    m_core->detector = PulseDetector();
    m_core->noiseDb = kMinLevelDb - 3.0f;
    m_core->levelDb = kMinLevelDb;
    pulse_data_clear(&m_core->ook);
    pulse_data_clear(&m_core->fsk);
}

void Rtl433::process(const dsp::cf* x, size_t n)
{
    if (!n)
        return;
    if (!m_core) {
        m_core = std::make_unique<Core>(this);
        m_core->baseband.setFm(m_classicFsk ? 0.1f : 0.2f);
    }
    Core& c = *m_core;
    c.iq.resize(2 * n);
    c.raw.resize(n);
    c.magnitude.resize(n);
    c.frequency.resize(n);
    for (size_t i = 0; i < n; ++i) {
        c.iq[2 * i] = int16_t(std::clamp(x[i].real() * 1.5f, -1.f, 1.f) * 32767.f);
        c.iq[2 * i + 1] = int16_t(std::clamp(x[i].imag() * 1.5f, -1.f, 1.f) * 32767.f);
    }
    trackNoise(c.baseband.magnitude(c.iq.data(), c.raw.data(), n));
    c.baseband.lowPass(c.raw.data(), c.magnitude.data(), n);
    c.baseband.frequency(c.iq.data(), c.frequency.data(), n);
    const quint64 start = m_samples;
    m_samples += n;
    for (;;) {
        const PulseDetector::Package p = c.detector.detect(c.magnitude.data(), c.frequency.data(), int(n), uint32_t(m_rate), start,
                                                           &c.ook, &c.fsk, m_classicFsk);
        if (p == PulseDetector::NoPackage)
            break;
        c.devices.run(p == PulseDetector::OokPackage ? &c.ook : &c.fsk, p == PulseDetector::FskPackage);
    }
}

// Follows the noise and looks for signals from 3 dB above it ("-Y autolevel").
void Rtl433::trackNoise(float db)
{
    Core& c = *m_core;
    if (db >= c.noiseDb + 3.0f) {
        c.noiseDb = (c.noiseDb * 31 + db) / 32;   // slow rise over 32 blocks
        return;
    }
    c.noiseDb = (c.noiseDb * 7 + db) / 8;   // fast fall over 8 blocks
    if (c.noiseDb < kMinLevelDb - 3.0f && std::fabs(c.levelDb - c.noiseDb - 3.0f) > 1.0f) {
        c.levelDb = c.noiseDb + 3.0f;
        c.detector.setLevels(c.levelDb, kMinSnrDb);
    }
}

// Most devices send everything several times: that is one report.
void Rtl433::found(const QString& model, const QString& text)
{
    const QString key = model + QLatin1Char(' ') + text;
    const quint64 window = quint64(2 * m_rate);
    m_said.removeIf([&](const QHash<QString, quint64>::iterator it) { return m_samples - it.value() > window; });
    const bool again = m_said.contains(key);
    m_said.insert(key, m_samples);
    if (!again && m_report)
        m_report(model, text);
}

} // namespace sdrint::decode
