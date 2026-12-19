// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <cstdint>
#include <vector>

namespace sdrint::device {

struct KnownUsbId {
    uint16_t vid;
    uint16_t pid;
    const char* name;
};

const std::vector<KnownUsbId>& knownRtlIds();
const KnownUsbId* findKnownId(uint16_t vid, uint16_t pid);

// Other SDR receivers (HackRF, Airspy, SDRplay, ...). sdrint cannot use
// them, but lists them so the user learns why a plugged-in SDR is ignored.
const KnownUsbId* findOtherSdr(uint16_t vid, uint16_t pid);

} // namespace sdrint::device
