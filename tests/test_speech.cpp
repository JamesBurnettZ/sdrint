// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Telling somebody talking from a carrier, a tone or noise that keeps the
// squelch open.
#include "radio/speech.h"

#include <QtTest>
#include <cmath>
#include <random>

using namespace sdrint;
using namespace sdrint::radio;

namespace {

constexpr double kRate = decode::TapBlock::kNarrowRate;

// seconds of NBFM at 64 kHz, audio(t) in -1..1, 2.5 kHz deviation, with noise
SpeechMeter::Result measure(const std::function<double(double)>& audio, double seconds, float noise, bool am = false)
{
    SpeechMeter m;
    std::mt19937 rng(3);
    std::normal_distribution<float> n(0.f, noise);
    double ph = 0;
    const size_t block = 1280;   // 20 ms
    for (size_t done = 0; done < size_t(seconds * kRate); done += block) {
        decode::TapBlock b;
        b.open = true;
        b.narrow.resize(block);
        for (size_t i = 0; i < block; ++i) {
            const double t = double(done + i) / kRate;
            const double a = audio(t);
            dsp::cf x;
            if (am) {
                x = dsp::cf(float(0.5 * (1 + 0.8 * a)), 0.f);
            } else {
                ph += 2 * M_PI * 2500 * a / kRate;
                x = std::polar(0.5f, float(ph));
            }
            b.narrow[i] = x + dsp::cf(n(rng), n(rng));
        }
        m.feed(b, am);
    }
    const SpeechMeter::Result r = m.result();
    qInfo("spread %.1f dB, range %.1f dB: %s", r.spreadDb, r.rangeDb, r.known ? (r.speech ? "speech" : "not speech") : "too short");
    return r;
}

double voice(double t)
{
    const double syl = std::max(0.0, std::sin(2 * M_PI * 4 * t));
    const double word = std::fmod(t, 1.0) < 0.75 ? 1.0 : 0.0;
    return (0.6 * std::sin(2 * M_PI * 400 * t) + 0.4 * std::sin(2 * M_PI * 900 * t)) * syl * word;
}

} // namespace

class TestSpeech : public QObject {
    Q_OBJECT
private slots:
    void speechIsSpeech()
    {
        const auto r = measure(voice, 3, 0.02f);
        QVERIFY(r.known);
        QVERIFY2(r.speech, qPrintable(QStringLiteral("spread %1 dB, range %2 dB").arg(r.spreadDb).arg(r.rangeDb)));
        const auto weak = measure(voice, 3, 0.15f);   // a weaker signal, still somebody
        QVERIFY2(weak.speech, qPrintable(QStringLiteral("spread %1 dB, range %2 dB").arg(weak.spreadDb).arg(weak.rangeDb)));
        const auto am = measure(voice, 3, 0.02f, true);   // airband
        QVERIFY2(am.speech, qPrintable(QStringLiteral("spread %1 dB, range %2 dB").arg(am.spreadDb).arg(am.rangeDb)));
    }

    void carrierToneAndNoiseAreNot()
    {
        const auto carrier = measure([](double) { return 0.0; }, 3, 0.02f);
        QVERIFY(carrier.known && !carrier.speech);
        const auto tone = measure([](double t) { return 0.7 * std::sin(2 * M_PI * 1000 * t); }, 3, 0.02f);
        QVERIFY2(tone.known && !tone.speech, qPrintable(QStringLiteral("spread %1 dB, range %2 dB").arg(tone.spreadDb).arg(tone.rangeDb)));
        const auto noise = measure([](double) { return 0.0; }, 3, 2.0f);   // no signal at all: FM noise
        QVERIFY2(noise.known && !noise.speech, qPrintable(QStringLiteral("spread %1 dB, range %2 dB").arg(noise.spreadDb).arg(noise.rangeDb)));
        const auto ctcss = measure([](double t) { return 0.15 * std::sin(2 * M_PI * 100 * t); }, 3, 0.02f);   // a code alone
        QVERIFY(ctcss.known && !ctcss.speech);
    }

    void tooShortToTell()
    {
        QVERIFY(!measure(voice, 0.3, 0.02f).known);
    }
};

QTEST_GUILESS_MAIN(TestSpeech)
#include "test_speech.moc"
