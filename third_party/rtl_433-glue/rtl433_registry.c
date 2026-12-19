/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * Glue between SDRInt and the vendored rtl_433 decoders: a table of every
 * device decoder listed in rtl_433_devices.h, exposed through plain C
 * functions the C++ receiver (engine/decode/rtl433.cpp) calls.
 */
#include "r_device.h"
#include "rtl_433_devices.h"
#include "sdrint_rtl433.h"

#define DECL(name) extern r_device name;
DEVICES
#undef DECL

static r_device *const sdrint_devices[] = {
#define DECL(name) &name,
    DEVICES
#undef DECL
};

int sdrint_rtl433_device_count(void)
{
    return (int)(sizeof(sdrint_devices) / sizeof(sdrint_devices[0]));
}

r_device *sdrint_rtl433_device(int index)
{
    if (index < 0 || index >= sdrint_rtl433_device_count())
        return 0;
    return sdrint_devices[index];
}
