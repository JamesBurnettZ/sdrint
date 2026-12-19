/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * C interface to the vendored rtl_433 decoders used by SDRInt.
 */
#ifndef SDRINT_RTL433_H
#define SDRINT_RTL433_H

#ifdef __cplusplus
extern "C" {
#endif

struct r_device;

/* Number of device decoders compiled in (all of rtl_433_devices.h). */
int sdrint_rtl433_device_count(void);
/* Template for decoder index (0-based); copy it before use. */
struct r_device *sdrint_rtl433_device(int index);

#ifdef __cplusplus
}
#endif

#endif
