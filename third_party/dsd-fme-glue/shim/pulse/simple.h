/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * Stands in for PulseAudio when dsd-fme is compiled into sdrint, which plays
 * the decoded voice itself. None of this is reached. */
#ifndef SDRINT_SHIM_PULSE_H
#define SDRINT_SHIM_PULSE_H
#include <stddef.h>
#include <stdint.h>
typedef struct sdrint_no_pulse pa_simple;
typedef struct sdrint_no_context pa_context;
typedef struct sdrint_no_sink pa_sink_info;
typedef struct sdrint_no_source pa_source_info;
typedef struct { int format; uint32_t rate; uint8_t channels; } pa_sample_spec;
typedef struct { int channels; } pa_channel_map;
typedef struct { uint32_t maxlength, tlength, prebuf, minreq, fragsize; } pa_buffer_attr;
typedef uint64_t pa_usec_t;
enum { PA_SAMPLE_S16NE, PA_SAMPLE_FLOAT32NE, PA_STREAM_PLAYBACK, PA_STREAM_RECORD };
#define pa_simple_new(server, name, dir, dev, stream, spec, map, attr, error) ((pa_simple *)NULL)
#define pa_simple_free(s) ((void)(s))
#define pa_simple_read(s, to, bytes, error) ((void)(s))
#define pa_simple_write(s, from, bytes, error) ((void)(s))
#define pa_simple_get_latency(s, error) ((pa_usec_t)0)
#define pa_strerror(e) ""
#endif
