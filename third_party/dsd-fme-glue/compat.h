/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * Included before every file of dsd-fme and mbelib. dsd-fme is a program: it
 * keeps its state in global variables, logs to stderr, writes audio to stdout
 * and ends with exit(). Here several of them run as threads of sdrint, so the
 * variables are thread-local and the rest goes to the functions below. */
#ifndef SDRINT_DSD_COMPAT_H
#define SDRINT_DSD_COMPAT_H

#ifdef __cplusplus
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#define SDRINT_TLS thread_local
extern "C" {
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <locale.h>
#include <unistd.h>
#define SDRINT_TLS _Thread_local
#endif

#include <stddef.h>

/* talkgroups and radios remembered by one decoder */
#define SDRINT_DSD_GROUPS 8192

int sdrint_dsd_fprintf(FILE *to, const char *format, ...);
void sdrint_dsd_audio(const void *pcm, size_t bytes);
struct tm *sdrint_dsd_localtime(const time_t *t);
#if defined(__GNUC__)
__attribute__((noreturn))
#endif
void sdrint_dsd_exit(void);

#ifdef __cplusplus
}
#endif

/* names that other libraries in sdrint use too */
#define crc4 dsd_crc4
#define crc7 dsd_crc7
#define crc8 dsd_crc8
#define hpf dsd_hpf

#define fprintf sdrint_dsd_fprintf
#define localtime sdrint_dsd_localtime
#ifndef __cplusplus
#define exit(code) sdrint_dsd_exit()
#define write(fd, pcm, bytes) (sdrint_dsd_audio((pcm), (bytes)), (ssize_t)(bytes))
#define setlocale(category, name) ((void)0)   /* it would change the whole application */
#endif

#endif
