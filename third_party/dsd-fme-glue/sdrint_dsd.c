/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * Runs dsd-fme inside sdrint: what its main() does with its options, and the
 * input, output and log of each decoder. The options are those of dsd-fme's
 * dsd_main.c (ISC licence, see third_party/dsd-fme/COPYRIGHT), as is
 * return_to_cc(), which is from its dsd_rigctl.c. */
#include "dsd.h"
#include "sdrint_dsd.h"

#undef fprintf
#undef localtime
#undef exit

#include <setjmp.h>
#include <stdarg.h>

/* Leaves dsd-fme from however deep in it. On Windows longjmp() would unwind
 * the stack through C code that has no need for it; GCC's own does not. */
#ifdef _WIN32
typedef void *escape[5];
#define ESCAPE_SET(e) __builtin_setjmp(e)
#define ESCAPE(e) __builtin_longjmp(e, 1)
#else
typedef jmp_buf escape;
#define ESCAPE_SET(e) setjmp(e)
#define ESCAPE(e) longjmp(e, 1)
#endif

typedef struct {
    const sdrint_dsd_config *config;
    dsd_opts *opts;
    int slot;   /* the one opts are set for */
    escape out;
    short in[960];
    size_t in_at, in_size;
    char text[4096];
    size_t text_size;
} run;

static SDRINT_TLS run *current;

volatile uint8_t exitflag;   /* always 0: sdrint_dsd_exit() ends a decoder */

static void flush_text(run *r)
{
    if (r->text_size)
        r->config->text(r->config->user, r->text, r->text_size);
    r->text_size = 0;
}

static void add_text(run *r, const char *text, size_t size)
{
    if (r->text_size + size > sizeof(r->text))
        flush_text(r);
    if (size > sizeof(r->text)) {
        r->config->text(r->config->user, text, size);
        return;
    }
    memcpy(r->text + r->text_size, text, size);
    r->text_size += size;
}

/* One character; "%lc" itself depends on the locale. */
static size_t utf8(unsigned c, char *to)
{
    if (c >= 0xD800 && c < 0xE000)
        c = '?';
    if (c < 0x80) {
        to[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        to[0] = (char)(0xC0 | c >> 6);
        to[1] = (char)(0x80 | (c & 0x3F));
        return 2;
    }
    to[0] = (char)(0xE0 | (c >> 12 & 0x0F));
    to[1] = (char)(0x80 | (c >> 6 & 0x3F));
    to[2] = (char)(0x80 | (c & 0x3F));
    return 3;
}

int sdrint_dsd_fprintf(FILE *to, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n;
    if (to != stderr || !current) {
        n = to == stderr ? 0 : vfprintf(to, format, args);
    } else if (!strcmp(format, "%lc")) {
        char c[4];
        n = (int)utf8(va_arg(args, unsigned) & 0xFFFF, c);
        add_text(current, c, (size_t)n);
    } else {
        char line[4096];
        n = vsnprintf(line, sizeof(line), format, args);
        if (n > 0)
            add_text(current, line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
    }
    va_end(args);
    return n;
}

struct tm *sdrint_dsd_localtime(const time_t *t)
{
    static SDRINT_TLS struct tm out;
#ifdef _WIN32
    return localtime_s(&out, t) ? NULL : &out;
#else
    return localtime_r(t, &out);
#endif
}

void sdrint_dsd_exit(void)
{
    ESCAPE(current->out);
}

void cleanupAndExit(dsd_opts *opts, dsd_state *state)
{
    UNUSED2(opts, state);
    sdrint_dsd_exit();
}

static void set_slot(dsd_opts *opts, int slot)
{
    if (slot == 1 || slot == 2) {
        opts->slot1_on = slot == 1;
        opts->slot2_on = slot == 2;
        opts->slot_preference = 3;
    } else {
        opts->slot1_on = opts->slot2_on = 1;
        opts->slot_preference = 2;
    }
}

sf_count_t sdrint_dsd_read(short *to, sf_count_t count)
{
    run *r = current;
    for (sf_count_t i = 0; i < count; i++) {
        if (r->in_at == r->in_size) {
            flush_text(r);
            r->in_at = 0;
            if (r->config->mode == '2' && r->config->slot_now) {
                const int slot = r->config->slot_now(r->config->user);
                if (slot != r->slot)
                    set_slot(r->opts, r->slot = slot);
            }
            r->in_size = r->config->read(r->config->user, r->in, sizeof(r->in) / sizeof(*r->in));
            if (!r->in_size)
                sdrint_dsd_exit();
        }
        to[i] = r->in[r->in_at++];
    }
    return count;
}

void sdrint_dsd_audio(const void *pcm, size_t bytes)
{
    flush_text(current);   /* the log says what is being heard */
    current->config->audio(current->config->user, (const short *)pcm, bytes);
}

static void set_slot(dsd_opts *opts, int slot);

static void configure(const sdrint_dsd_config *c, dsd_opts *opts, dsd_state *state)
{
    opts->audio_in_type = 1;
    opts->audio_out_type = 1;
    opts->split = 1;

    opts->frame_dstar = c->mode == 'a';
    opts->frame_x2tdma = c->mode == 'a';
    opts->frame_p25p1 = c->mode == 'a' || c->mode == '1';
    opts->frame_p25p2 = c->mode == 'a' || c->mode == '2';
    opts->frame_dmr = c->mode == 'a' || c->mode == 's';
    opts->frame_ysf = c->mode == 'a';
    opts->frame_nxdn48 = c->mode == 'i';
    opts->frame_nxdn96 = c->mode == 'n';
    opts->frame_dpmr = c->mode == 'm';
    opts->frame_m17 = c->mode == 'z';
    opts->frame_provoice = c->mode == 'h';

    opts->mod_c4fm = 1;
    opts->mod_qpsk = 0;
    opts->mod_gfsk = 0;
    state->rf_mod = 0;

    const int two = c->mode == 'a' || c->mode == 's' || c->mode == '2';   /* time slots */
    opts->pulse_digi_rate_out = 8000;
    opts->pulse_digi_out_channels = two ? 2 : 1;
    opts->dmr_stereo = two;
    opts->dmr_mono = 0;
    if (!two || c->mode == '2')
        state->dmr_stereo = 0;

    switch (c->mode) {
    case '1':
        opts->ssize = 36;
        opts->msize = 15;
        break;
    case '2':
        state->samplesPerSymbol = 8;
        state->symbolCenter = 3;
        if (c->p25_system) {
            state->p2_wacn = c->p25_system >> 24;
            state->p2_sysid = (c->p25_system >> 12) & 0xFFF;
            state->p2_cc = c->p25_system & 0xFFF;
            if (state->p2_wacn && state->p2_sysid && state->p2_cc)
                state->p2_hardset = 1;
        }
        if (c->slot == 1 || c->slot == 2)
            set_slot(opts, c->slot);
        break;
    case 'i':
    case 'm':
        state->samplesPerSymbol = 20;
        state->symbolCenter = 10;
        break;
    case 'z':
        opts->use_cosine_filter = 0;
        break;
    case 'h':
        state->ea_mode = 0;
        state->esk_mask = 0;
        state->samplesPerSymbol = 5;
        state->symbolCenter = 2;
        opts->mod_c4fm = 0;
        opts->mod_gfsk = 1;
        state->rf_mod = 2;
        break;
    default:
        break;
    }
}

void sdrint_dsd_init(void)
{
    InitAllFecFunction();
}

void sdrint_dsd_run(const sdrint_dsd_config *config)
{
    run *r = calloc(1, sizeof(*r));
    dsd_opts *opts = calloc(1, sizeof(*opts));
    dsd_state *state = calloc(1, sizeof(*state));
    if (r && opts && state) {
        r->config = config;
        r->opts = opts;
        r->slot = config->slot == 1 || config->slot == 2 ? config->slot : 0;
        current = r;
        initOpts(opts);
        initState(state);
        init_audio_filters(state);
        init_rrc_filter_memory();
        configure(config, opts, state);
        if (state->group_array && state->event_history_s && !ESCAPE_SET(r->out))
            liveScanner(opts, state);
        current = NULL;

        free(state->dibit_buf);
        free(state->dmr_payload_buf);
        free(state->audio_out_buf);
        free(state->audio_out_bufR);
        free(state->audio_out_float_buf);
        free(state->audio_out_float_bufR);
        free(state->cur_mp);
        free(state->prev_mp);
        free(state->prev_mp_enhanced);
        free(state->cur_mp2);
        free(state->prev_mp2);
        free(state->prev_mp_enhanced2);
        if (state->codec2_3200)
            codec2_destroy(state->codec2_3200);
        if (state->codec2_1600)
            codec2_destroy(state->codec2_1600);
        free(state->group_array);
        free(state->event_history_s);
    }
    free(state);
    free(opts);
    free(r);
}

/* ---- What sdrint leaves out of dsd-fme: the terminal, tuning a receiver,
 * the serial port and the network. None of it is switched on. */

void ncursesOpen(dsd_opts *opts, dsd_state *state) { UNUSED2(opts, state); }
void ncursesPrinter(dsd_opts *opts, dsd_state *state) { UNUSED2(opts, state); }
void ncursesMenu(dsd_opts *opts, dsd_state *state) { UNUSED2(opts, state); }
void ncursesClose() {}
void resumeScan(dsd_opts *opts, dsd_state *state) { UNUSED2(opts, state); }
long int GetCurrentFreq(int sockfd) { UNUSED(sockfd); return 0; }
bool SetFreq(int sockfd, long int freq) { UNUSED2(sockfd, freq); return false; }
bool SetModulation(int sockfd, int bandwidth) { UNUSED2(sockfd, bandwidth); return false; }
void rtl_udp_tune(dsd_opts *opts, dsd_state *state, long int frequency) { UNUSED3(opts, state, frequency); }
int UDPBind(char *hostname, int portno) { UNUSED2(hostname, portno); return 0; }
int Connect(char *hostname, int portno) { UNUSED2(hostname, portno); return 0; }
void udp_socket_blaster(dsd_opts *opts, dsd_state *state, size_t nsam, void *data) { UNUSED4(opts, state, nsam, data); }
void udp_socket_blasterA(dsd_opts *opts, dsd_state *state, size_t nsam, void *data) { UNUSED4(opts, state, nsam, data); }

void return_to_cc(dsd_opts *opts, dsd_state *state)
{
    memset(state->nxdn_sacch_frame_segment, 1, sizeof(state->nxdn_sacch_frame_segment));
    memset(state->nxdn_sacch_frame_segcrc, 1, sizeof(state->nxdn_sacch_frame_segcrc));
    memset(state->active_channel, 0, sizeof(state->active_channel));
    dmr_reset_blocks(opts, state);
    state->lasttg = state->lasttgR = 0;
    state->lastsrc = state->lastsrcR = 0;
    state->gi[0] = state->gi[1] = -1;
    state->payload_algid = state->payload_algidR = 0;
    state->payload_keyid = state->payload_keyidR = 0;
    state->payload_mi = state->payload_miR = state->payload_miP = state->payload_miN = 0;
    opts->p25_is_tuned = 0;
    state->p25_vc_freq[0] = state->p25_vc_freq[1] = 0;
    state->last_cc_sync_time = time(NULL);
    if (state->p25_cc_is_tdma == 0) {
        state->samplesPerSymbol = 10;
        state->symbolCenter = 4;
    }
    if (state->p25_cc_is_tdma == 1) {
        state->samplesPerSymbol = 8;
        state->symbolCenter = 3;
    }
}
