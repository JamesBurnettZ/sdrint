/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * Stands in for libsndfile when dsd-fme is compiled into sdrint. Its input is
 * the samples handed to sdrint_dsd_run(); it writes no files. */
#ifndef SDRINT_SHIM_SNDFILE_H
#define SDRINT_SHIM_SNDFILE_H
#include <stddef.h>
typedef struct sdrint_no_file SNDFILE;
typedef long long sf_count_t;
typedef struct { sf_count_t frames; int samplerate, channels, format, sections, seekable; } SF_INFO;
enum { SFM_READ, SFM_WRITE, SFM_RDWR };
enum { SF_FORMAT_RAW = 0, SF_FORMAT_WAV = 0, SF_FORMAT_PCM_16 = 0, SF_ENDIAN_LITTLE = 0 };
#ifdef __cplusplus
extern "C" {
#endif
/* waits for samples; does not return once the decoder has been stopped */
sf_count_t sdrint_dsd_read(short *to, sf_count_t count);
#ifdef __cplusplus
}
#endif
#define sf_read_short(file, to, count) ((void)(file), sdrint_dsd_read((to), (count)))
#define sf_write_short(file, from, count) ((void)(file), (void)(from), (void)(count))
#define sf_write_sync(file) ((void)(file))
#define sf_open(path, mode, info) ((void)(info), (SNDFILE *)NULL)
#define sf_open_fd(fd, mode, info, own) ((void)(info), (SNDFILE *)NULL)
#define sf_close(file) ((void)(file))
#define sf_strerror(file) ""
#endif
