// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#ifndef SDRINT_VERSION
#define SDRINT_VERSION "0.0.0"
#endif

namespace sdrint {
inline const char* appName() { return "sdrint"; }
inline const char* appVersion() { return SDRINT_VERSION; }
}
