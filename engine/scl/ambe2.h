/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 SDRInt contributors
 *
 * The AMBE+2 voice decoder, which sdrint does not contain as machine code:
 * its source, in SCL, is compiled on the user's computer when they ask for it
 * (Settings, Voice codecs). Until then these functions do nothing and give -1,
 * and AMBE+2 voice (DMR, NXDN, dPMR, Yaesu Fusion, P25 Phase 2) stays silent.
 *
 * What the source must contain (ambe2.scl in the cmbe repository):
 *   struct parms { float w0; int L; int K; int Vl[57]; float Ml[57]; float log2Ml[57];
 *                  float PHIl[57]; float PSIl[57]; float gamma; int un; int repeat; int swn; };
 *   int  ecc_c0(int fr[4][24]);               errors corrected in C0
 *   int  ecc_data(int fr[4][24], int d[49]);  the 49 bits of a frame, and errors corrected in C1
 *   void demodulate(int fr[4][24]);           removes the scrambling of C1
 *   int  decode_parms(int d[49], parms cur, parms prev);   as mbelib's mbe_decodeAmbe2450Parms
 */
#ifndef SDRINT_SCL_AMBE2_H
#define SDRINT_SCL_AMBE2_H

#ifdef __cplusplus
extern "C" {
#endif

struct mbe_parameters;

int sdrint_ambe2_ready(void);
int sdrint_ambe2_ecc_c0(char fr[4][24]);
int sdrint_ambe2_ecc_data(char fr[4][24], char* d);
int sdrint_ambe2_demodulate(char fr[4][24]);
int sdrint_ambe2_decode_parms(const char* d, struct mbe_parameters* cur, struct mbe_parameters* prev);

#ifdef __cplusplus
}

#include <string>

namespace sdrint::codec {

// Compiles the source and, if it is a valid AMBE+2 decoder, puts it to use.
bool installAmbe2(const std::string& source, std::string* error, std::string* version);
void removeAmbe2();
bool ambe2Ready();
std::string ambe2Version();
std::string ambe2RunError();   // the last time it failed while decoding; empty: never

} // namespace sdrint::codec
#endif

#endif
