/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors */
#ifndef SDRINT_DSTAR_HEADER_H
#define SDRINT_DSTAR_HEADER_H
#include <stdint.h>
/* The header's checksum over its first 39 bytes, with the byte sent first in the high half. */
uint16_t sdrint_dstar_crc(const uint8_t *bytes, int count);
#endif
