/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * The D-STAR radio header, after the JARL D-STAR specification. It takes the
 * place of dsd-fme's dstar_header.c, descramble.h and fcs.h, which are under
 * version 2 of the GPL only and so cannot be part of sdrint. */
#include "dsd.h"
#include "dstar_header.h"

enum { CODED = 660, INFO = CODED / 2, BYTES = 41 };

uint16_t sdrint_dstar_crc(const uint8_t *bytes, int count)
{
    /* CRC-CCITT, least significant bit first */
    unsigned crc = 0xFFFF;
    for (int i = 0; i < count; i++) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; bit++)
            crc = crc & 1 ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    crc = ~crc & 0xFFFF;
    return (uint16_t)((crc << 8 | crc >> 8) & 0xFFFF);
}

/* Takes off the scrambler, x^7 + x^4 + 1 starting from 0000111, and puts the
 * bits back in order: they were written by rows of 24 and sent by columns. */
static void arrange(const int *received, uint8_t *coded)
{
    uint8_t scrambler[CODED];
    for (int i = 0; i < CODED; i++)
        scrambler[i] = i < 7 ? i >= 4 : scrambler[i - 7] ^ scrambler[i - 4];
    int next = 0;
    for (int column = 0; column < 24; column++)
        for (int at = column; at < CODED; at += 24, next++)
            coded[at] = (received[next] & 1) ^ scrambler[next];
}

/* Viterbi decoder for the rate 1/2 code 1+D+D^2, 1+D^2, which starts and ends
 * at zero. A state is the last bit (1) and the one before it (2). */
static void decode(const uint8_t *coded, uint8_t *info)
{
    uint8_t from[INFO][4];
    int cost[4] = {0, CODED, CODED, CODED};
    for (int i = 0; i < INFO; i++) {
        int best[4];
        for (int state = 0; state < 4; state++) {
            const int bit = state & 1, last = state >> 1;
            best[state] = -1;
            for (int older = 0; older < 2; older++) {
                const int previous = last | older << 1;
                const int c = cost[previous] + ((bit ^ last ^ older) != coded[2 * i]) + ((bit ^ older) != coded[2 * i + 1]);
                if (best[state] < 0 || c < best[state]) {
                    best[state] = c;
                    from[i][state] = (uint8_t)previous;
                }
            }
        }
        memcpy(cost, best, sizeof(cost));
    }
    int state = 0;
    for (int i = INFO - 1; i >= 0; i--) {
        info[i] = state & 1;
        state = from[i][state];
    }
}

void dstar_header_decode(dsd_state *state, int radioheaderbuffer[660])
{
    uint8_t coded[CODED], info[INFO], bytes[BYTES] = {0};
    arrange(radioheaderbuffer, coded);
    decode(coded, info);
    for (int i = 0; i < BYTES * 8; i++)   /* least significant bit first */
        bytes[i / 8] |= (uint8_t)(info[i] << (i % 8));

    char rpt2[9] = {0}, rpt1[9] = {0}, dst[9] = {0}, src[13] = {0};
    memcpy(rpt2, bytes + 3, 8);
    memcpy(rpt1, bytes + 11, 8);
    memcpy(dst, bytes + 19, 8);
    memcpy(src, bytes + 27, 12);

    fprintf(stderr, " RPT 2: %s RPT 1: %s DST: %s SRC: %s", rpt2, rpt1, dst, src);
    static const char *const flags[5] = {" DATA", " REPEATER", " INTERRUPTED", " CONTROL SIGNAL", " URGENT"};
    for (int i = 0; i < 5; i++)
        if (bytes[0] & (0x80 >> i))
            fprintf(stderr, "%s", flags[i]);

    memcpy(state->dstar_rpt2, rpt2, sizeof(rpt2));
    memcpy(state->dstar_rpt1, rpt1, sizeof(rpt1));
    memcpy(state->dstar_dst, dst, sizeof(dst));
    memcpy(state->dstar_src, src, sizeof(src));
}
