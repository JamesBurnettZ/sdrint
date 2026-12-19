/*
 * SPDX-License-Identifier: ISC
 * Copyright (C) 2010 mbelib Author
 * Copyright (C) 2026 SDRInt contributors
 *
 * mbelib's AMBE+2 (3600x2450) functions, as dsd-fme calls them. The decoding
 * itself is not here: it is done by the AMBE+2 source the user compiled in
 * sdrint (see engine/scl/ambe2.h). Without it the voice is silence.
 * The rest is mbelib's own handling of frames, from ambe3600x2450.c.
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
 * REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
 * AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY SPECIAL, DIRECT,
 * INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
 * LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
 * OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

#include <string.h>

#include "mbelib.h"
#include "ambe2.h"

int mbe_eccAmbe3600x2450C0 (char ambe_fr[4][24])
{
  const int errs = sdrint_ambe2_ecc_c0 (ambe_fr);
  return errs < 0 ? 0 : errs;
}

int mbe_eccAmbe3600x2450Data (char ambe_fr[4][24], char *ambe_d)
{
  const int errs = sdrint_ambe2_ecc_data (ambe_fr, ambe_d);
  if (errs < 0)
    {
      memset (ambe_d, 0, 49);
      return 0;
    }
  return errs;
}

void mbe_demodulateAmbe3600x2450Data (char ambe_fr[4][24])
{
  sdrint_ambe2_demodulate (ambe_fr);
}

int mbe_decodeAmbe2450Parms (char *ambe_d, mbe_parms * cur_mp, mbe_parms * prev_mp)
{
  const int r = sdrint_ambe2_decode_parms (ambe_d, cur_mp, prev_mp);
  return r < 0 ? 2 : r;   /* as an erasure: silence */
}

void mbe_processAmbe2450Dataf (float *aout_buf, int *errs, int *errs2, char *err_str, char ambe_d[49], mbe_parms * cur_mp, mbe_parms * prev_mp, mbe_parms * prev_mp_enhanced, int uvquality)
{
  int i, bad;

  if (!sdrint_ambe2_ready ())
    {
      mbe_synthesizeSilencef (aout_buf);
      mbe_initMbeParms (cur_mp, prev_mp, prev_mp_enhanced);
      *err_str = 0;
      return;
    }
  for (i = 0; i < *errs2; i++)
    {
      *err_str = '=';
      err_str++;
    }
  /* not a bad decode: which kind of frame to make (voice, repeat, silence, erasure, tone) */
  bad = mbe_decodeAmbe2450Parms (ambe_d, cur_mp, prev_mp);
  if (bad == 2)
    {
      *err_str = 'E';
      err_str++;
      cur_mp->repeat = 0;
    }
  else if (bad == 3 || bad == 7)
    {
      *err_str = 'T';
      err_str++;
      cur_mp->repeat = 0;
    }
  else if (*errs2 > 3)
    {
      mbe_useLastMbeParms (cur_mp, prev_mp);
      cur_mp->repeat++;
      *err_str = 'R';
      err_str++;
    }
  else
    {
      cur_mp->repeat = 0;
    }

  if (bad == 0)
    {
      if (cur_mp->repeat <= 3)
        {
          mbe_moveMbeParms (cur_mp, prev_mp);
          mbe_spectralAmpEnhance (cur_mp);
          mbe_synthesizeSpeechf (aout_buf, cur_mp, prev_mp_enhanced, uvquality);
          mbe_moveMbeParms (cur_mp, prev_mp_enhanced);
        }
      else
        {
          *err_str = 'M';
          err_str++;
          mbe_synthesizeSilencef (aout_buf);
          mbe_initMbeParms (cur_mp, prev_mp, prev_mp_enhanced);
        }
    }
  else if (bad == 7 && *errs < 2 && *errs2 < 3)
    {
      mbe_synthesizeTonef (aout_buf, ambe_d, cur_mp);
      mbe_moveMbeParms (cur_mp, prev_mp);
    }
  else
    {
      mbe_synthesizeSilencef (aout_buf);
      mbe_initMbeParms (cur_mp, prev_mp, prev_mp_enhanced);
    }
  *err_str = 0;
}

void mbe_processAmbe2450Data (short *aout_buf, int *errs, int *errs2, char *err_str, char ambe_d[49], mbe_parms * cur_mp, mbe_parms * prev_mp, mbe_parms * prev_mp_enhanced, int uvquality)
{
  float float_buf[160];

  mbe_processAmbe2450Dataf (float_buf, errs, errs2, err_str, ambe_d, cur_mp, prev_mp, prev_mp_enhanced, uvquality);
  mbe_floattoshort (float_buf, aout_buf);
}

void mbe_processAmbe3600x2450Framef (float *aout_buf, int *errs, int *errs2, char *err_str, char ambe_fr[4][24], char ambe_d[49], mbe_parms * cur_mp, mbe_parms * prev_mp, mbe_parms * prev_mp_enhanced, int uvquality)
{
  *errs = 0;
  *errs2 = 0;
  *errs = mbe_eccAmbe3600x2450C0 (ambe_fr);
  mbe_demodulateAmbe3600x2450Data (ambe_fr);
  *errs2 = *errs;
  *errs2 += mbe_eccAmbe3600x2450Data (ambe_fr, ambe_d);

  mbe_processAmbe2450Dataf (aout_buf, errs, errs2, err_str, ambe_d, cur_mp, prev_mp, prev_mp_enhanced, uvquality);
}

void mbe_processAmbe3600x2450Frame (short *aout_buf, int *errs, int *errs2, char *err_str, char ambe_fr[4][24], char ambe_d[49], mbe_parms * cur_mp, mbe_parms * prev_mp, mbe_parms * prev_mp_enhanced, int uvquality)
{
  float float_buf[160];

  mbe_processAmbe3600x2450Framef (float_buf, errs, errs2, err_str, ambe_fr, ambe_d, cur_mp, prev_mp, prev_mp_enhanced, uvquality);
  mbe_floattoshort (float_buf, aout_buf);
}
