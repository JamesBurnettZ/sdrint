/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * dsd-fme as a function. Each call is one decoder and needs a thread of its
 * own, with a stack of SDRINT_DSD_STACK bytes. No keys can be given to it:
 * encrypted voice stays muted. */
#ifndef SDRINT_DSD_H
#define SDRINT_DSD_H

#include <stddef.h>

#define SDRINT_DSD_STACK (16 * 1024 * 1024)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* dsd-fme's -f option: '1' P25 phase 1, '2' phase 2, 's' DMR, 'a' several,
     * 'i' NXDN 4800, 'n' NXDN 9600, 'm' dPMR, 'z' M17, 'h' EDACS and ProVoice */
    char mode;
    /* phase 2: the WACN, system ID and NAC in hexadecimal (-X), or 0 */
    unsigned long long p25_system;
    /* phase 2: the time slot to play (-V), 0 for both */
    int slot;
    /* phase 2, optional: the time slot to play now, asked while it runs, so
     * a decoder can follow calls from one slot to the other without starting
     * afresh */
    int (*slot_now)(void *user);

    void *user;
    /* Waits for up to count samples (48 kHz). 0: stop. */
    size_t (*read)(void *user, short *to, size_t count);
    /* What dsd-fme logs, in pieces of any length (UTF-8). */
    void (*text)(void *user, const char *text, size_t bytes);
    /* Decoded voice: 16 bit, 8 kHz, one channel or two by the mode. */
    void (*audio)(void *user, const short *pcm, size_t bytes);
} sdrint_dsd_config;

/* Call once, before the first decoder. */
void sdrint_dsd_init(void);
/* Decodes until read() returns 0. */
void sdrint_dsd_run(const sdrint_dsd_config *config);

#ifdef __cplusplus
}
#endif
#endif
