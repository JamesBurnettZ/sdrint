// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Sensors and remotes in the ISM bands: rtl_433's device decoders
// (third_party/rtl_433) behind a C++ port of its receiver, files
// src/baseband.c, src/pulse_detect.c, src/pulse_detect_fsk.c and src/r_api.c:
//   Copyright (C) 2012 by Benjamin Larsson <benjamin@southpole.se>
//   Copyright (C) 2015 Tommy Vestermark
//   Copyright (C) 2018 Christian W. Zuckschwerdt <zany@triq.net>
// licensed GPL-2.0-or-later; this C++ version is GPL-3.0-or-later.
#pragma once

#include "decode/native_decoders.h"

#include <QHash>
#include <memory>

namespace sdrint::decode {

class Rtl433 {
public:
    Rtl433();
    ~Rtl433();
    Rtl433(const Rtl433&) = delete;
    Rtl433& operator=(const Rtl433&) = delete;

    void configure(double rate, double centerHz, Report r);   // reports the model and "name=value ..."
    void process(const dsp::cf* x, size_t n);
    void found(const QString& model, const QString& text);    // for the device decoders

private:
    struct Core;
    void trackNoise(float db);

    std::unique_ptr<Core> m_core;
    Report m_report;
    double m_rate = 256000;
    bool m_classicFsk = true;   // below 800 MHz, as in rtl_433
    quint64 m_samples = 0;
    QHash<QString, quint64> m_said;
};

} // namespace sdrint::decode
