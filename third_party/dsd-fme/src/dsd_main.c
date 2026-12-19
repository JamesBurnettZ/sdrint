/*
 * Changed for sdrint: see UPSTREAM.txt
 *
 * Copyright (C) 2010 DSD Author
 * GPG Key ID: 0x3F1D7FD0 (74EF 430D F7F2 0A48 FCE6  F630 FAA2 635D 3F1D 7FD0)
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

 #define _MAIN

 #include "dsd.h"
 #include "p25p1_const.h"
 #include "x2tdma_const.h"
 #include "dstar_const.h"
 #include "nxdn_const.h"
 #include "dmr_const.h"
 #include "provoice_const.h"
 
 
 #ifdef USE_RTLSDR
 #include <rtl-sdr.h>
 #endif
 

 int pretty_colors()
 {
     fprintf (stderr,"%sred\n", KRED);
     fprintf (stderr,"%sgreen\n", KGRN);
     fprintf (stderr,"%syellow\n", KYEL);
     fprintf (stderr,"%sblue\n", KBLU);
     fprintf (stderr,"%smagenta\n", KMAG);
     fprintf (stderr,"%scyan\n", KCYN);
     fprintf (stderr,"%swhite\n", KWHT);
     fprintf (stderr,"%snormal\n", KNRM);
 
     return 0;
 }
 
 
 #include "p25p1_heuristics.h"
 
 #ifdef LIMAZULUTWEAKS
 char * FM_banner[9] = {
   "                                                         ",
   " ██████╗  ██████╗██████╗               ███╗     ███████╗",
   " ██╔══██╗██╔════╝██╔══██╗              ███║     ╚════██║",
   " ██║  ██║╚█████╗ ██║  ██║    Lima      ███║       ███╔═╝",
   " ██║  ██║ ╚═══██╗██║  ██║    Zulu      ███║     ██╔══╝  ",
   " ██████╔╝██████╔╝██████╔╝  Edition VI  ████████╗███████╗",
   " ╚═════╝ ╚═════╝ ╚═════╝               ╚═══════╝╚══════╝",
   "                                                        "
 };
 #else
 char * FM_banner[9] = {
   "                                                        ",
   " ██████╗  ██████╗██████╗     ███████╗███╗   ███╗███████╗",
   " ██╔══██╗██╔════╝██╔══██╗    ██╔════╝████╗ ████║██╔════╝",
   " ██║  ██║╚█████╗ ██║  ██║    █████╗  ██╔████╔██║█████╗  ",
   " ██║  ██║ ╚═══██╗██║  ██║    ██╔══╝  ██║╚██╔╝██║██╔══╝  ",
   " ██████╔╝██████╔╝██████╔╝    ██║     ██║ ╚═╝ ██║███████╗",
   " ╚═════╝ ╚═════╝ ╚═════╝     ╚═╝     ╚═╝     ╚═╝╚══════╝",
   "                                                        "
 };
 #endif
 
 int comp (const void *a, const void *b)
 {
   if (*((const int *) a) == *((const int *) b))
     return 0;
   else if (*((const int *) a) < *((const int *) b))
     return -1;
   else
     return 1;
 }
 
 //struct for checking existence of directory to write to
 struct stat st = {0};
 char wav_file_directory[1024] = {0};
 char dsp_filename[1024] = {0};
 SDRINT_TLS unsigned long long int p2vars = 0;
 
 char * pEnd; //bugfix
 
 SDRINT_TLS int slotson = 3;
 
 void
 noCarrier (dsd_opts * opts, dsd_state * state)
 {


    //when no carrier sync, rotate the symbol out file every hour, if enabled
    rotate_symbol_out_file(opts, state); //this should handle any conventional system where no sync conditions occur when no activity
 
   if (opts->floating_point == 1)
   {
     state->aout_gain = opts->audio_gain;
     state->aout_gainR = opts->audio_gain;
   }
 
   //clear heuristics from last carrier signal
   if (opts->frame_p25p1 == 1 && opts->use_heuristics == 1)
   {
     initialize_p25_heuristics(&state->p25_heuristics);
     initialize_p25_heuristics(&state->inv_p25_heuristics);
   }
 
   //only do it here on the tweaks
   #ifdef LIMAZULUTWEAKS
   state->nxdn_last_ran = -1;
   state->nxdn_last_rid = 0;
   state->nxdn_last_tg = 0;
   #endif
 
   //experimental conventional frequency scanner mode
   if (opts->scanner_mode == 1 && ( (time(NULL) - state->last_cc_sync_time) > opts->trunk_hangtime))
   {
 
     //always do these -- makes sense during scanning
     state->nxdn_last_ran = -1; //
     state->nxdn_last_rid = 0;
     state->nxdn_last_tg = 0;
 
     if (state->lcn_freq_roll >= state->lcn_freq_count)
     {
       state->lcn_freq_roll = 0; //reset to zero
     }
     //check that we have a non zero value first, then tune next frequency
     if (state->trunk_lcn_freq[state->lcn_freq_roll] != 0)
     {
       //rigctl
       if (opts->use_rigctl == 1)
       {
         if (opts->setmod_bw != 0 )  SetModulation(opts->rigctl_sockfd, opts->setmod_bw);
         SetFreq(opts->rigctl_sockfd, state->trunk_lcn_freq[state->lcn_freq_roll]);
       }
       //rtl
       if (opts->audio_in_type == 3)
       {
         #ifdef USE_RTLSDR
         rtl_dev_tune(opts, state->trunk_lcn_freq[state->lcn_freq_roll]);
         #endif
       }
 
     }
     state->lcn_freq_roll++;
     state->last_cc_sync_time = time(NULL);
   }
   //end experimental conventional frequency scanner mode
 
   //tune back to last known CC when using trunking after x second hangtime
   if (opts->p25_trunk == 1 && opts->p25_is_tuned == 1 && ( (time(NULL) - state->last_cc_sync_time) > opts->trunk_hangtime) )
   {
     if (state->p25_cc_freq != 0)
     {
 
       //cap+ rest channel - redundant?
       if (state->dmr_rest_channel != -1)
       {
         if (state->trunk_chan_map[state->dmr_rest_channel] != 0)
         {
           state->p25_cc_freq = state->trunk_chan_map[state->dmr_rest_channel];
         }
       }
 
       if (opts->use_rigctl == 1) //rigctl tuning
       {
         if (opts->setmod_bw != 0 ) SetModulation(opts->rigctl_sockfd, opts->setmod_bw);
         SetFreq(opts->rigctl_sockfd, state->p25_cc_freq);
         state->dmr_rest_channel = -1; //maybe?
       }
       //rtl
       else if (opts->audio_in_type == 3)
       {
         #ifdef USE_RTLSDR
         rtl_dev_tune (opts, state->p25_cc_freq);
         state->dmr_rest_channel = -1;
         #endif
       }
 
       opts->p25_is_tuned = 0;
       state->edacs_tuned_lcn = -1;
 
       state->last_cc_sync_time = time(NULL);
       //test to switch back to 10/4 P1 QPSK for P25 FDMA CC
 
       //if P25p2 VCH and going back to P25p1 CC, flip symbolrate
       if (state->p25_cc_is_tdma == 0) //is set on signal from P25 TSBK or MAC_SIGNAL
       {
         state->samplesPerSymbol = 10;
         state->symbolCenter = 4;
         //re-enable both slots
         opts->slot1_on = 1;
         opts->slot2_on = 1;
       }
       //if P25p1 SNDCP channel (or revert) and going to a P25 TDMA CC
       else if (state->p25_cc_is_tdma == 1)
       {
         state->samplesPerSymbol = 8;
         state->symbolCenter = 3;
         //re-enable both slots (in case of late entry voice, MAC_SIGNAL can turn them back off)
         opts->slot1_on = 1;
         opts->slot2_on = 1;
       }
     }
     //zero out vc frequencies?
     state->p25_vc_freq[0] = 0;
     state->p25_vc_freq[1] = 0;
 
     memset(state->active_channel, 0, sizeof(state->active_channel));
 
     state->is_con_plus = 0; //flag off
   }
 
   state->dibit_buf_p = state->dibit_buf + 200;
   memset (state->dibit_buf, 0, sizeof (int) * 200);
   //dmr buffer
   state->dmr_payload_p = state->dmr_payload_buf + 200;
   memset (state->dmr_payload_buf, 0, sizeof (int) * 200);
   memset (state->dmr_stereo_payload, 1, sizeof(int) * 144);
   //dmr buffer end
 
   //close MBE out files
   if (opts->mbe_out_f != NULL) closeMbeOutFile (opts, state);
   if (opts->mbe_out_fR != NULL) closeMbeOutFileR (opts, state);
 
   state->jitter = -1;
   state->lastsynctype = -1;
   state->carrier = 0;
   state->max = 15000;
   state->min = -15000;
   state->center = 0;
   state->err_str[0] = 0;
   state->err_strR[0] = 0;
   sprintf (state->fsubtype, "              ");
   sprintf (state->ftype, "             ");
   state->errs = 0;
   state->errs2 = 0;
 
   //zero out right away if not trunking
   if (opts->p25_trunk == 0)
   {
     state->lasttg = 0;
     state->lastsrc = 0;
     state->lasttgR = 0;
     state->lastsrcR = 0;
     state->gi[0] = -1;
     state->gi[1] = -1;
 
     //zero out vc frequencies?
     state->p25_vc_freq[0] = 0;
     state->p25_vc_freq[1] = 0;
 
     //only reset cap+ rest channel if not trunking
     state->dmr_rest_channel = -1;
 
     //DMR Color Code
    //  state->dmr_color_code = 16; //disabled
 
     //zero out nxdn site/srv/cch info if not trunking
     state->nxdn_location_site_code = 0;
     state->nxdn_location_sys_code = 0;
     sprintf (state->nxdn_location_category, "%s", " ");
 
     //channel access information
     state->nxdn_rcn = 0;
     state->nxdn_base_freq = 0;
     state->nxdn_step = 0;
     state->nxdn_bw = 0;
 
     //dmr mfid branding and site parms
     sprintf(state->dmr_branding_sub, "%s", "");
     sprintf(state->dmr_branding, "%s", "");
     sprintf (state->dmr_site_parms, "%s", "");
   }
 
   //The new event history should not require this, but revert if other random issues suddenly come up
   //this was mainly for preventling numbers blipping out on signal fade, but also leaves stale values
   //on occassion when carrier drops and return to control channel, doesn't close wav files in that instance
  //  if (opts->p25_trunk == 1 && opts->p25_is_tuned == 1 && time(NULL) - state->last_cc_sync_time > opts->trunk_hangtime)
   {
     state->lasttg = 0;
     state->lastsrc = 0;
     state->lasttgR = 0;
     state->lastsrcR = 0;
     state->gi[0] = -1;
     state->gi[1] = -1;
    //  state->nxdn_last_ran = -1; //
     state->nxdn_last_rid = 0;
     state->nxdn_last_tg = 0;
 
   }
 
   state->lastp25type = 0;
   state->repeat = 0;
   state->nac = 0;
   state->numtdulc = 0;
   sprintf (state->slot1light, "%s", "");
   sprintf (state->slot2light, "%s", "");
   state->firstframe = 0;
   memset (state->aout_max_buf, 0, sizeof (float) * 200);
   state->aout_max_buf_p = state->aout_max_buf;
   state->aout_max_buf_idx = 0;
 
   memset (state->aout_max_bufR, 0, sizeof (float) * 200);
   state->aout_max_buf_pR = state->aout_max_bufR;
   state->aout_max_buf_idxR = 0;
 
   sprintf (state->algid, "________");
   sprintf (state->keyid, "________________");
   mbe_initMbeParms (state->cur_mp, state->prev_mp, state->prev_mp_enhanced);
   mbe_initMbeParms (state->cur_mp2, state->prev_mp2, state->prev_mp_enhanced2);
 
   state->dmr_ms_mode = 0;
 
   //not sure if desirable here or not just yet, may need to disable a few of these
   state->payload_mi  = 0;
   state->payload_miR = 0;
   state->payload_mfid = 0;
   state->payload_mfidR = 0;
   state->payload_algid = 0;
   state->payload_algidR = 0;
   state->payload_keyid = 0;
   state->payload_keyidR = 0;
 
   state->HYTL = 0;
   state->HYTR = 0;
   state->DMRvcL = 0;
   state->DMRvcR = 0;
   state->dropL = 256;
   state->dropR = 256;
 
   state->payload_miN = 0;
   state->p25vc = 0;
   state->payload_miP = 0;
 
   //ks array storage and counters
   memset (state->ks_octetL, 0, sizeof(state->ks_octetL));
   memset (state->ks_octetR, 0, sizeof(state->ks_octetR));
   memset (state->ks_bitstreamL, 0, sizeof(state->ks_bitstreamL));
   memset (state->ks_bitstreamR, 0, sizeof(state->ks_bitstreamR));
   state->octet_counter = 0;
   state->bit_counterL = 0;
   state->bit_counterR = 0;
 
   //xl specific, we need to know if the ESS is from HDU, or from LDU2
   state->xl_is_hdu = 0;
 
   //NXDN, when a new IV has arrived
   state->nxdn_new_iv = 0;
 
   //initialize dmr data header source
   state->dmr_lrrp_source[0] = 0;
   state->dmr_lrrp_source[1] = 0;
   state->dmr_lrrp_target[0] = 0;
   state->dmr_lrrp_target[1] = 0;
 
 
   //initialize data header bits
   state->data_header_blocks[0] = 1;  //initialize with 1, otherwise we may end up segfaulting when no/bad data header
   state->data_header_blocks[1] = 1; //when trying to fill the superframe and 0-1 blocks give us an overflow
   state->data_header_padding[0] = 0;
   state->data_header_padding[1] = 0;
   state->data_header_format[0] = 7;
   state->data_header_format[1] = 7;
   state->data_header_sap[0] = 0;
   state->data_header_sap[1] = 0;
   state->data_block_counter[0] = 1;
   state->data_block_counter[1] = 1;
   state->data_p_head[0] = 0;
   state->data_p_head[1] = 0;
   state->data_block_poc[0] = 0;
   state->data_block_poc[1] = 0;
   state->data_byte_ctr[0] = 0;
   state->data_byte_ctr[1] = 0;
   state->data_ks_start[0] = 0;
   state->data_ks_start[1] = 0;
 
   state->dmr_encL = 0;
   state->dmr_encR = 0;
 
   state->dmrburstL = 17;
   state->dmrburstR = 17;
 
   //reset P2 ESS_B fragments and 4V counter
   for (short i = 0; i < 4; i++)
   {
     state->ess_b[0][i] = 0;
     state->ess_b[1][i] = 0;
   }
   state->fourv_counter[0] = 0;
   state->fourv_counter[1] = 0;
   state->voice_counter[0] = 0;
   state->voice_counter[1] = 0;
 
   //values displayed in ncurses terminal
   // state->p25_vc_freq[0] = 0;
   // state->p25_vc_freq[1] = 0;
 
   //new nxdn stuff
   state->nxdn_part_of_frame = 3;
   state->nxdn_ran = 0;
   state->nxdn_sf = 0;
   memset (state->nxdn_sacch_frame_segcrc, 1, sizeof(state->nxdn_sacch_frame_segcrc)); //init on 1, bad CRC all
   state->nxdn_sacch_non_superframe = TRUE;
   memset (state->nxdn_sacch_frame_segment, 1, sizeof(state->nxdn_sacch_frame_segment));
   state->nxdn_alias_block_number = 0;
   memset (state->nxdn_alias_block_segment, 0, sizeof(state->nxdn_alias_block_segment));
   sprintf (state->nxdn_call_type, "%s", "");
 
   //unload keys when using keylaoder
   if (state->keyloader == 1)
   {
     state->R = 0; //NXDN, or RC4 (slot 1)
     state->RR = 0; //RC4 (slot 2)
     state->K = 0; //BP
     state->K1 = 0; //tera 10/32/64 char BP
     state->K2 = 0;
     state->K3 = 0;
     state->K4 = 0;
     memset (state->A1, 0, sizeof(state->A1));
     memset (state->A2, 0, sizeof(state->A2));
     memset (state->A3, 0, sizeof(state->A3));
     memset (state->A4, 0, sizeof(state->A4));
     memset (state->aes_key_loaded, 0, sizeof (state->aes_key_loaded));
     state->H = 0; //shim for above
   }
 
   //forcing key application will re-enable this at the time of voice tx
   state->nxdn_cipher_type = 0;
 
   //dmr overaching manufacturer in use for a particular system or radio
   // state->dmr_mfid = -1;
 
   //dmr slco stuff
   memset(state->dmr_cach_fragment, 1, sizeof(state->dmr_cach_fragment));
   state->dmr_cach_counter = 0;
 
   //initialize unified dmr pdu 'superframe'
   memset (state->dmr_pdu_sf, 0, sizeof (state->dmr_pdu_sf));
   memset (state->data_header_valid, 0, sizeof(state->data_header_valid));
 
   //initialize cap+ bits and block num storage
   memset (state->cap_plus_csbk_bits, 0, sizeof(state->cap_plus_csbk_bits));
   memset (state->cap_plus_block_num, 0, sizeof(state->cap_plus_block_num));
 
   //init confirmed data individual block crc as invalid
   memset (state->data_block_crc_valid, 0, sizeof(state->data_block_crc_valid));
 
   //embedded signalling
   memset(state->dmr_embedded_signalling, 0, sizeof(state->dmr_embedded_signalling));
 
   //late entry mi fragments
   memset (state->late_entry_mi_fragment, 0, sizeof (state->late_entry_mi_fragment));
 
   //dmr talker alias new/fixed stuff
   memset(state->dmr_alias_format, 0, sizeof(state->dmr_alias_format));
   memset(state->dmr_alias_block_len, 0, sizeof(state->dmr_alias_block_len));
   memset(state->dmr_alias_char_size, 0, sizeof(state->dmr_alias_char_size));
   memset(state->dmr_alias_block_segment, 0, sizeof(state->dmr_alias_block_segment));
   memset(state->dmr_embedded_gps, 0, sizeof(state->dmr_embedded_gps));
   memset(state->dmr_lrrp_gps, 0, sizeof(state->dmr_lrrp_gps));
 
   //Generic Talker Alias String
   memset(state->generic_talker_alias, 0, sizeof(state->generic_talker_alias));
 
   // memset(state->active_channel, 0, sizeof(state->active_channel));
 
   //REMUS! multi-purpose call_string
   sprintf (state->call_string[0], "%s", "                     "); //21 spaces
   sprintf (state->call_string[1], "%s", "                     "); //21 spaces
 
   if (time(NULL) - state->last_cc_sync_time > 10) //ten seconds of no carrier
   {
     state->dmr_rest_channel = -1;
     state->p25_vc_freq[0] = 0;
     state->p25_vc_freq[1] = 0;
     state->dmr_mfid = -1;
     sprintf(state->dmr_branding_sub, "%s", "");
     sprintf(state->dmr_branding, "%s", "");
     sprintf (state->dmr_site_parms, "%s", "");
     opts->p25_is_tuned = 0;
     memset(state->active_channel, 0, sizeof(state->active_channel));
   }
 
   opts->dPMR_next_part_of_superframe = 0;
 
   state->dPMRVoiceFS2Frame.CalledIDOk  = 0;
   state->dPMRVoiceFS2Frame.CallingIDOk = 0;
   memset(state->dPMRVoiceFS2Frame.CalledID, 0, 8);
   memset(state->dPMRVoiceFS2Frame.CallingID, 0, 8);
   memset(state->dPMRVoiceFS2Frame.Version, 0, 8);
 
   sprintf (state->dpmr_caller_id, "%s", "      ");
   sprintf (state->dpmr_target_id, "%s", "      ");
 
   //YSF Fusion Call Strings
   sprintf (state->ysf_tgt, "%s", "          "); //10 spaces
   sprintf (state->ysf_src, "%s", "          "); //10 spaces
   sprintf (state->ysf_upl, "%s", "          "); //10 spaces
   sprintf (state->ysf_dnl, "%s", "          "); //10 spaces
   sprintf (state->ysf_rm1, "%s", "     "); //5 spaces
   sprintf (state->ysf_rm2, "%s", "     "); //5 spaces
   sprintf (state->ysf_rm3, "%s", "     "); //5 spaces
   sprintf (state->ysf_rm4, "%s", "     "); //5 spaces
   memset (state->ysf_txt, 0, sizeof(state->ysf_txt));
   state->ysf_dt = 9;
   state->ysf_fi = 9;
   state->ysf_cm = 9;
 
   //DSTAR Call Strings
   sprintf (state->dstar_rpt1, "%s", "        "); //8 spaces
   sprintf (state->dstar_rpt2, "%s", "        "); //8 spaces
   sprintf (state->dstar_dst,  "%s", "        "); //8 spaces
   sprintf (state->dstar_src,  "%s", "        "); //8 spaces
   sprintf (state->dstar_txt,  "%s", "        "); //8 spaces
   sprintf (state->dstar_gps,  "%s", "        "); //8 spaces
 
   //M17 Storage
   memset (state->m17_lsf, 0, sizeof(state->m17_lsf));
   memset (state->m17_pkt, 0, sizeof(state->m17_pkt));
   state->m17_str_dt = 9;
 
   state->m17_dst = 0;
   state->m17_src = 0;
   state->m17_can = 0;
   memset(state->m17_dst_csd, 0, sizeof(state->m17_dst_csd));
   memset(state->m17_src_csd, 0, sizeof(state->m17_src_csd));
   sprintf (state->m17_dst_str, "%s", "");
   sprintf (state->m17_src_str, "%s", "");
 
   state->m17_enc = 0;
   state->m17_enc_st = 0;
   memset(state->m17_meta, 0, sizeof(state->m17_meta));
   memset(state->m17_aes_iv, 0, sizeof(state->m17_aes_iv));

   memset(state->m17_text_string, 0, sizeof(state->m17_text_string));
   memset(state->m17_gnss_string, 0, sizeof(state->m17_gnss_string));
   memset(state->m17_data_string, 0, sizeof(state->m17_data_string));
   memset(state->m17_meta_string, 0, sizeof(state->m17_meta_string));
   sprintf (state->m17_text_string, "%s", "");
   sprintf (state->m17_gnss_string, "%s", "");
   sprintf (state->m17_data_string, "%s", "");
   sprintf (state->m17_meta_string, "%s", "");

   state->m17_viterbi_err = 0.0f;
 
   //set float temp buffer to baseline
   memset (state->audio_out_temp_buf, 0.0f, sizeof(state->audio_out_temp_buf));
   memset (state->audio_out_temp_bufR, 0.0f, sizeof(state->audio_out_temp_bufR));
 
   //set float temp buffer to baseline
   memset (state->f_l, 0.0f, sizeof(state->f_l));
   memset (state->f_r, 0.0f, sizeof(state->f_r));
 
   //set float temp buffer to baseline
   memset (state->f_l4, 0.0f, sizeof(state->f_l4));
   memset (state->f_r4, 0.0f, sizeof(state->f_r4));
 
   //zero out the short sample storage buffers
   memset (state->s_l, 0, sizeof(state->s_l));
   memset (state->s_r, 0, sizeof(state->s_r));
   memset (state->s_l4, 0, sizeof(state->s_l4));
   memset (state->s_r4, 0, sizeof(state->s_r4));
 
   memset (state->s_lu, 0, sizeof(state->s_lu));
   memset (state->s_ru, 0, sizeof(state->s_ru));
   memset (state->s_l4u, 0, sizeof(state->s_l4u));
   memset (state->s_r4u, 0, sizeof(state->s_r4u));

   //we do reset the counter, but not the static_ks_bits
   memset (state->static_ks_counter, 0, sizeof(state->static_ks_counter));
 
 } //nocarrier
 
 void
 initOpts (dsd_opts * opts)
 {
   opts->floating_point = 0; //use floating point audio output
   opts->onesymbol = 10;
   opts->mbe_in_file[0] = 0;
   opts->mbe_in_f = NULL;
   opts->errorbars = 1;
   opts->datascope = 0;
   opts->symboltiming = 0;
   opts->verbose = 2;
   opts->p25enc = 0;
   opts->p25lc = 0;
   opts->p25status = 0;
   opts->p25tg = 0;
   opts->scoperate = 15;
   #ifdef __CYGWIN__
   sprintf (opts->audio_in_dev, "/dev/dsp");
   sprintf (opts->audio_out_dev, "/dev/dsp");
   #else
   sprintf (opts->audio_in_dev, "pulse");
   sprintf (opts->audio_out_dev, "pulse");
   #endif
   opts->audio_in_fd = -1;
   opts->audio_out_fd = -1;
   opts->audio_out_fdR = -1;
 
   opts->split = 0;
   opts->playoffset = 0;
   opts->playoffsetR = 0;
   sprintf (opts->wav_out_dir, "%s", "./WAV");
   opts->mbe_out_dir[0] = 0;
   opts->mbe_out_file[0] = 0;
   opts->mbe_out_fileR[0] = 0; //second slot on a TDMA system
   opts->mbe_out_path[0] = 0;
   opts->mbe_out_f = NULL;
   opts->mbe_out_fR = NULL; //second slot on a TDMA system
   opts->audio_gain = 0;
   opts->audio_gainR = 0;
   opts->audio_gainA = 50.0f; //scale of 1 - 100
   opts->audio_out = 1;
   opts->wav_out_file[0] = 0;
   opts->wav_out_fileR[0] = 0;
   opts->wav_out_file_raw[0] = 0;
   opts->wav_custom_tag[0] = 0;
   opts->symbol_out_file[0] = 0;
   opts->lrrp_out_file[0] = 0;
   opts->event_out_file[0] = 0;
   //csv import filenames
   opts->group_in_file[0] = 0;
   opts->lcn_in_file[0] = 0;
   opts->chan_in_file[0] = 0;
   opts->key_in_file[0] = 0;
   //end import filenames
   opts->szNumbers[0] = 0;
   opts->symbol_out_f = NULL;
   opts->symbol_out_file_creation_time = time(NULL);
   opts->symbol_out_file_is_auto = 0;
   opts->mbe_out = 0;
   opts->mbe_outR = 0; //second slot on a TDMA system
   opts->wav_out_f = NULL;
   opts->wav_out_fR = NULL;
   opts->wav_out_raw = NULL;
 
   opts->dmr_stereo_wav = 0; //flag for per call dmr stereo wav recordings
   opts->static_wav_file = 0; //single static wav file for decoding duration
   //opts->wav_out_fd = -1;
   opts->serial_baud = 115200;
   sprintf (opts->serial_dev, "/dev/ttyUSB0");
   opts->resume = 0;
   opts->frame_dstar = 1;
   opts->frame_x2tdma = 1;
   opts->frame_p25p1 = 1;
   opts->frame_p25p2 = 1;
   opts->frame_nxdn48 = 0;
   opts->frame_nxdn96 = 0;
   opts->frame_dmr = 1;
   opts->frame_dpmr = 0;
   opts->frame_provoice = 0;
   opts->frame_ysf = 1;
   opts->frame_m17 = 0;
   opts->mod_c4fm = 1;
   opts->mod_qpsk = 0;
   opts->mod_gfsk = 0;
   opts->uvquality = 3;
   opts->inverted_x2tdma = 1;    // most transmitter + scanner + sound card combinations show inverted signals for this
   opts->inverted_dmr = 0;       // most transmitter + scanner + sound card combinations show non-inverted signals for this
   opts->inverted_nxdn = 0;      //only seek pos by default to reduce false sync pattern detections
   opts->mod_threshold = 26;
   opts->ssize = 128; //36 default, max is 128, much cleaner data decodes on Phase 2 cqpsk at max
   opts->msize = 1024; //15 default, max is 1024, much cleaner data decodes on Phase 2 cqpsk at max
   opts->playfiles = 0;
   opts->delay = 0;
   opts->use_cosine_filter = 1;
   opts->unmute_encrypted_p25 = 0;
   //all RTL user options -- enabled AGC by default due to weak signal related issues
   opts->rtl_dev_index = 0;        //choose which device we want by index number
   opts->rtl_gain_value = 0;     //mid value, 0 - AGC - 0 to 49 acceptable values
   opts->rtl_gain_actual = -100; //mirror dongle.gain actual values -100 is AUTO_GAIN, else nearest_gain(dongle.dev, dongle.gain);
   opts->rtl_squelch_level = 100; //100 by default, but only affects NXDN and dPMR during framesync test, compared to RMS value
   opts->rtl_volume_multiplier = 2; //sample multiplier; This multiplies the sample value to produce a higher 'inlvl' for the demodulator
   opts->rtl_udp_port = 0; //set UDP port for RTL remote -- 0 by default, will be making this optional for some external/legacy use cases (edacs-fm, etc)
   opts->rtl_bandwidth = 12; //default is 12, reverted back to normal on this (no inherent benefit)
   opts->rtlsdr_ppm_error = 0; //initialize ppm with 0 value;
   opts->rtlsdr_center_freq = 850000000; //set to an initial value (if user is using a channel map, then they won't need to specify anything other than -i rtl if desired)
   opts->rtl_started = 0;
   opts->rtl_rms = 0; //root means square power level on rtl input signal
   //end RTL user options
   opts->pulse_raw_rate_in   = 48000;
   opts->pulse_raw_rate_out  = 48000;//
   opts->pulse_digi_rate_in  = 48000;
   opts->pulse_digi_rate_out = 8000; //
   opts->pulse_raw_in_channels   = 1;
   opts->pulse_raw_out_channels  = 1;
   opts->pulse_digi_in_channels  = 1; //2
   opts->pulse_digi_out_channels = 2; //new default for AUTO
   memset (opts->pa_input_idx, 0, 100*sizeof(char));
   memset (opts->pa_output_idx, 0, 100*sizeof(char));
 
   opts->wav_sample_rate = 48000; //default value (DSDPlus uses 96000 on raw signal wav files)
   opts->wav_interpolator = 1; //default factor of 1 on 48000; 2 on 96000; sample rate / decimator
   opts->wav_decimator = 48000; //maybe for future use?
 
   sprintf (opts->output_name, "AUTO");
   opts->pulse_flush = 1; //set 0 to flush, 1 for flushed
   opts->use_ncurses_terminal = 0;
   opts->ncurses_compact = 0;
   opts->ncurses_history = 1;
   #ifdef LIMAZULUTWEAKS
   opts->ncurses_compact = 1;
   #endif
   opts->payload = 0;
   opts->inverted_dpmr = 0;
   opts->dmr_mono = 0;
   opts->dmr_stereo = 1;
   opts->aggressive_framesync = 1;
 
   //this may not matter so much, since its already checked later on
   //but better safe than sorry I guess
   #ifdef __CYGWIN__
   opts->audio_in_type = 9;  //only assign when configured
   opts->audio_out_type = 9; //only assign when configured
   #else
   opts->audio_in_type = 0;
   opts->audio_out_type = 0;
   #endif
 
   opts->lrrp_file_output = 0;
 
   opts->dmr_mute_encL = 1;
   opts->dmr_mute_encR = 1;
 
   opts->monitor_input_audio = 0; //enable with -8
   opts->analog_only = 0; //only turned on with -fA
 
   opts->inverted_p2 = 0;
   opts->p2counter = 0;
 
   opts->call_alert = 0; //call alert beeper for ncurses
 
   //rigctl options
   opts->use_rigctl = 0;
   opts->rigctl_sockfd = 0;
   opts->rigctlportno = 4532; //TCP Port Number; GQRX - 7356; SDR++ - 4532
   sprintf (opts->rigctlhostname, "%s", "localhost");
 
   //UDP Socket Blaster Audio
   opts->udp_sockfd  = 0;
   opts->udp_sockfdA = 0;
   opts->udp_portno = 23456; //default port, same os OP25's sockaudio.py
   sprintf (opts->udp_hostname, "%s", "127.0.0.1");
 
   //tcp input options
   opts->tcp_sockfd = 0;
   opts->tcp_portno = 7355; //default favored by SDR++
   sprintf (opts->tcp_hostname, "%s", "localhost");
 
   opts->p25_trunk = 0; //0 disabled, 1 is enabled
   opts->p25_is_tuned = 0; //set to 1 if currently on VC, set back to 0 on carrier drop
   opts->trunk_hangtime = 1; //1 second hangtime by default before tuning back to CC, going sub 1 sec causes issues with cc slip
 
   opts->scanner_mode = 0; //0 disabled, 1 is enabled
 
   //reverse mute
   opts->reverse_mute = 0;
 
   //setmod bandwidth
   opts->setmod_bw = 0; //default to 0 - off
 
   //DMR Location Area - DMRLA B***S***
   opts->dmr_dmrla_is_set = 0;
   opts->dmr_dmrla_n = 0;
 
   //DMR Late Entry
   opts->dmr_le = 1; //re-enabled again
 
   //Trunking - Use Group List as Allow List
   opts->trunk_use_allow_list = 0; //disabled by default
 
   //Trunking - Tune Group Calls
   opts->trunk_tune_group_calls = 1; //enabled by default
 
   //Trunking - Tune Private Calls
   opts->trunk_tune_private_calls = 1; //enabled by default
 
   //Trunking - Tune Data Calls
   opts->trunk_tune_data_calls = 0; //disabled by default
 
   //Trunking - Tune Encrypted Calls (P25 only on applicable grants with svc opts)
   opts->trunk_tune_enc_calls = 1; //enabled by default
 
   opts->dPMR_next_part_of_superframe = 0;
 
   //OSS audio - Slot Preference
   //slot preference is used during OSS audio playback to
   //prefer one tdma voice slot over another when both are playing back
   //this is a fix to OSS 48k/1 output
   #ifdef __CYGWIN__
   opts->slot_preference = 0; //default prefer slot 1 -- state->currentslot = 0;
   #else
   opts->slot_preference = 2; //use 2 since integrating the Stereo Channel Patch;
   #endif
   //hardset slots to synthesize
   opts->slot1_on = 1;
   opts->slot2_on = 1;
 
   //enable filter options
   opts->use_lpf = 0;
   opts->use_hpf = 1;
   opts->use_pbf = 1;
   opts->use_hpf_d = 1;
 
   //this is a quick bugfix for issues with OSS and TDMA slot 1/2 audio level mismatch
   #ifdef __CYGWIN__
   opts->use_hpf_d = 0;
   #endif
 
   //dsp structured file
   opts->dsp_out_file[0] = 0;
   opts->use_dsp_output = 0;
 
   //Use P25p1 heuristics
   opts->use_heuristics = 0;
 
 } //initopts
 
 void
 initState (dsd_state * state)
 {
 
   int i, j;
   // state->testcounter = 0;
   state->last_dibit = 0;
   state->dibit_buf = malloc (sizeof (int) * 1000000);
   state->dibit_buf_p = state->dibit_buf + 200;
   memset (state->dibit_buf, 0, sizeof (int) * 200);
   //dmr buffer -- double check this set up
   state->dmr_payload_buf = malloc (sizeof (int) * 1000000);
   state->dmr_payload_p = state->dmr_payload_buf + 200;
   memset (state->dmr_payload_buf, 0, sizeof (int) * 200);
   memset (state->dmr_stereo_payload, 1, sizeof(int) * 144);
   //dmr buffer end
   state->repeat = 0;
 
   //Bitmap Filtering Options
   state->audio_smoothing = 0;
 
   memset (state->audio_out_temp_buf, 0.0f, sizeof(state->audio_out_temp_buf));
   memset (state->audio_out_temp_bufR, 0.0f, sizeof(state->audio_out_temp_bufR));
 
   //set float temp buffer to baseline
   memset (state->f_l, 0.0f, sizeof(state->f_l));
   memset (state->f_r, 0.0f, sizeof(state->f_r));
 
   //set float temp buffer to baseline
   memset (state->f_l4, 0.0f, sizeof(state->f_l4));
   memset (state->f_r4, 0.0f, sizeof(state->f_r4));
 
   //zero out the short sample storage buffers
   memset (state->s_l, 0, sizeof(state->s_l));
   memset (state->s_r, 0, sizeof(state->s_r));
   memset (state->s_l4, 0, sizeof(state->s_l4));
   memset (state->s_r4, 0, sizeof(state->s_r4));
 
   memset (state->s_lu, 0, sizeof(state->s_lu));
   memset (state->s_ru, 0, sizeof(state->s_ru));
   memset (state->s_l4u, 0, sizeof(state->s_l4u));
   memset (state->s_r4u, 0, sizeof(state->s_r4u));
 
   state->audio_out_buf = malloc (sizeof (short) * 1000000);
   state->audio_out_bufR = malloc (sizeof (short) * 1000000);
   memset (state->audio_out_buf, 0, 100 * sizeof (short));
   memset (state->audio_out_bufR, 0, 100 * sizeof (short));
   //analog/raw signal audio buffers
   state->analog_sample_counter = 0; //when it reaches 960, then dump the raw/analog audio signal and reset
   memset (state->analog_out, 0, sizeof(state->analog_out) );
   //
   state->audio_out_buf_p = state->audio_out_buf + 100;
   state->audio_out_buf_pR = state->audio_out_bufR + 100;
   state->audio_out_float_buf = malloc (sizeof (float) * 1000000);
   state->audio_out_float_bufR = malloc (sizeof (float) * 1000000);
   memset (state->audio_out_float_buf, 0, 100 * sizeof (float));
   memset (state->audio_out_float_bufR, 0, 100 * sizeof (float));
   state->audio_out_float_buf_p = state->audio_out_float_buf + 100;
   state->audio_out_float_buf_pR = state->audio_out_float_bufR + 100;
   state->audio_out_idx = 0;
   state->audio_out_idx2 = 0;
   state->audio_out_idxR = 0;
   state->audio_out_idx2R = 0;
   state->audio_out_temp_buf_p = state->audio_out_temp_buf;
   state->audio_out_temp_buf_pR = state->audio_out_temp_bufR;
   //state->wav_out_bytes = 0;
   state->center = 0;
   state->jitter = -1;
   state->synctype = -1;
   state->min = -15000;
   state->max = 15000;
   state->lmid = 0;
   state->umid = 0;
   state->minref = -12000;
   state->maxref = 12000;
   state->lastsample = 0;
   for (i = 0; i < 128; i++)
     {
       state->sbuf[i] = 0;
     }
   state->sidx = 0;
   for (i = 0; i < 1024; i++)
     {
       state->maxbuf[i] = 15000;
     }
   for (i = 0; i < 1024; i++)
     {
       state->minbuf[i] = -15000;
     }
   state->midx = 0;
   state->err_str[0] = 0;
   state->err_strR[0] = 0;
   sprintf (state->fsubtype, "              ");
   sprintf (state->ftype, "             ");
   state->symbolcnt = 0;
   state->symbolc = 0; //
   state->rf_mod = 0;
   state->numflips = 0;
   state->lastsynctype = -1;
   state->lastp25type = 0;
   state->offset = 0;
   state->carrier = 0;
   for (i = 0; i < 25; i++)
     {
       for (j = 0; j < 16; j++)
         {
           state->tg[i][j] = 48;
         }
     }
   state->tgcount = 0;
   state->lasttg = 0;
   state->lastsrc = 0;
   state->lasttgR = 0;
   state->lastsrcR = 0;
   state->gi[0] = -1;
   state->gi[1] = -1;
   state->eh_index = 0;
   state->eh_slot = 0;
   state->nac = 0;
   state->errs = 0;
   state->errs2 = 0;
   state->mbe_file_type = -1;
   state->optind = 0;
   state->numtdulc = 0;
   state->firstframe = 0;
   sprintf (state->slot1light, "%s", "");
   sprintf (state->slot2light, "%s", "");
   state->aout_gain = 25.0f;
   state->aout_gainR = 25.0f;
   state->aout_gainA = 0.0f; //use purely as a display or internal value, no user setting
   memset (state->aout_max_buf, 0, sizeof (float) * 200);
   state->aout_max_buf_p = state->aout_max_buf;
   state->aout_max_buf_idx = 0;
 
   memset (state->aout_max_bufR, 0, sizeof (float) * 200);
   state->aout_max_buf_pR = state->aout_max_bufR;
   state->aout_max_buf_idxR = 0;
 
   state->samplesPerSymbol = 10;
   state->symbolCenter = 4;
   sprintf (state->algid, "________");
   sprintf (state->keyid, "________________");
   state->currentslot = 0;
   state->cur_mp = malloc (sizeof (mbe_parms));
   state->prev_mp = malloc (sizeof (mbe_parms));
   state->prev_mp_enhanced = malloc (sizeof (mbe_parms));
 
   state->cur_mp2 = malloc (sizeof (mbe_parms));
   state->prev_mp2 = malloc (sizeof (mbe_parms));
   state->prev_mp_enhanced2 = malloc (sizeof (mbe_parms));
 
   mbe_initMbeParms (state->cur_mp, state->prev_mp, state->prev_mp_enhanced);
   mbe_initMbeParms (state->cur_mp2, state->prev_mp2, state->prev_mp_enhanced2);
   state->p25kid = 0;
 
   state->debug_audio_errors = 0;
   state->debug_audio_errorsR = 0;
   state->debug_header_errors = 0;
   state->debug_header_critical_errors = 0;
   state->debug_mode = 0;
 
   state->nxdn_last_ran = -1;
   state->nxdn_last_rid = 0;
   state->nxdn_last_tg = 0;
   state->nxdn_cipher_type = 0;
   state->nxdn_key = 0;
   sprintf (state->nxdn_call_type, "%s", "");
   state->payload_miN = 0;
 
   state->dpmr_color_code = -1;
 
   state->payload_mi  = 0;
   state->payload_miR = 0;
   state->payload_mfid = 0;
   state->payload_mfidR = 0;
   state->payload_algid = 0;
   state->payload_algidR = 0;
   state->payload_keyid = 0;
   state->payload_keyidR = 0;
 
   //init P2 ESS_B fragments and 4V counter
   for (short i = 0; i < 4; i++)
   {
     state->ess_b[0][i] = 0;
     state->ess_b[1][i] = 0;
   }
   state->fourv_counter[0] = 0;
   state->fourv_counter[1] = 0;
   state->voice_counter[0] = 0;
   state->voice_counter[1] = 0;
 
   state->K = 0;
   state->R = 0;
   state->RR = 0;
   state->H = 0;
   state->K1 = 0;
   state->K2 = 0;
   state->K3 = 0;
   state->K4 = 0;
   state->forced_alg_id = 0; //force key priority over settings from fid/so
 
   state->dmr_stereo = 0; //1, or 0?
   state->dmrburstL = 17; //initialize at higher value than possible
   state->dmrburstR = 17; //17 in char array is set for ERR
   state->dmr_so    = 0;
   state->dmr_soR   = 0;
   state->dmr_fid   = 0;
   state->dmr_fidR  = 0;
   state->dmr_flco  = 0;
   state->dmr_flcoR = 0;
   state->dmr_ms_mode = 0;
 
   state->HYTL = 0;
   state->HYTR = 0;
   state->DMRvcL = 0;
   state->DMRvcR = 0;
   state->dropL = 256;
   state->dropR = 256;

   state->tyt_ap = 0;
   state->tyt_bp = 0;
   state->tyt_ep = 0;
   state->retevis_ap = 0;
   state->baofeng_ap = 0;
   state->csi_ee = 0;

   state->ken_sc = 0;
   state->any_bp = 0;
   state->straight_ks = 0;
   state->straight_mod = 0;
 
   //ks array storage and counters
   memset (state->ks_octetL, 0, sizeof(state->ks_octetL));
   memset (state->ks_octetR, 0, sizeof(state->ks_octetR));
   memset (state->ks_bitstreamL, 0, sizeof(state->ks_bitstreamL));
   memset (state->ks_bitstreamR, 0, sizeof(state->ks_bitstreamR));
   state->octet_counter = 0;
   state->bit_counterL = 0;
   state->bit_counterR = 0;

   memset (state->static_ks_bits, 0, sizeof(state->static_ks_bits));
   memset (state->static_ks_counter, 0, sizeof(state->static_ks_counter));
 
   //AES Specific Variables
   memset (state->aes_key, 0, sizeof(state->aes_key));
   memset (state->aes_iv, 0, sizeof(state->aes_iv));
   memset (state->aes_ivR, 0, sizeof(state->aes_ivR));
   memset (state->A1, 0, sizeof(state->A1));
   memset (state->A2, 0, sizeof(state->A2));
   memset (state->A3, 0, sizeof(state->A3));
   memset (state->A4, 0, sizeof(state->A4));
   memset (state->aes_key_loaded, 0, sizeof (state->aes_key_loaded));
 
   //xl specific, we need to know if the ESS is from HDU, or from LDU2
   state->xl_is_hdu = 0;
 
   //NXDN, when a new IV has arrived
   state->nxdn_new_iv = 0;
 
   state->p25vc = 0;
   state->payload_miP = 0;
   state->payload_miN = 0;
 
   //initialize dmr data header source
   state->dmr_lrrp_source[0] = 0;
   state->dmr_lrrp_source[1] = 0;
   state->dmr_lrrp_target[0] = 0;
   state->dmr_lrrp_target[1] = 0;
 
 
   //initialize data header bits
   state->data_header_blocks[0] = 1;  //initialize with 1, otherwise we may end up segfaulting when no/bad data header
   state->data_header_blocks[1] = 1; //when trying to fill the superframe and 0-1 blocks give us an overflow
   state->data_header_padding[0] = 0;
   state->data_header_padding[1] = 0;
   state->data_header_format[0] = 7;
   state->data_header_format[1] = 7;
   state->data_header_sap[0] = 0;
   state->data_header_sap[1] = 0;
   state->data_block_counter[0] = 1;
   state->data_block_counter[1] = 1;
   state->data_p_head[0] = 0;
   state->data_p_head[1] = 0;
   state->data_block_poc[0] = 0;
   state->data_block_poc[1] = 0;
   state->data_byte_ctr[0] = 0;
   state->data_byte_ctr[1] = 0;
   state->data_ks_start[0] = 0;
   state->data_ks_start[1] = 0;
 
   state->menuopen = 0; //is the ncurses menu open, if so, don't process frame sync
 
   state->dmr_encL = 0;
   state->dmr_encR = 0;
 
   //P2 variables
   state->p2_wacn = 0;
   state->p2_sysid = 0;
   state->p2_cc = 0;
   state->p2_siteid = 0;
   state->p2_rfssid = 0;
   state->p2_hardset = 0;
   state->p2_is_lcch = 0;
   state->p25_cc_is_tdma = 2; //init on 2, TSBK NET_STS will set 0, TDMA NET_STS will set 1. //used to determine if we need to change symbol rate when cc hunting
 
   //experimental symbol file capture read throttle
   state->symbol_throttle = 100; //throttle speed
   state->use_throttle = 0; //only use throttle if set to 1
 
   state->p2_scramble_offset = 0;
   state->p2_vch_chan_num = 0;
 
   //p25 iden_up values
   state->p25_chan_iden = 0;
   for (int i = 0; i < 16; i++)
   {
     state->p25_chan_type[i] = 0;
     state->p25_trans_off[i] = 0;
     state->p25_chan_spac[i] = 0;
     state->p25_base_freq[i] = 0;
   }
 
   //values displayed in ncurses terminal
   state->p25_cc_freq = 0;
   state->p25_vc_freq[0] = 0;
   state->p25_vc_freq[1] = 0;
 
   //edacs - may need to make these user configurable instead for stability on non-ea systems
   state->ea_mode = -1; //init on -1, 0 is standard, 1 is ea
   state->edacs_vc_call_type = 0;
   state->esk_mask = 0x0; //esk mask value
   state->edacs_site_id = 0;
   state->edacs_sys_id = 0;
   state->edacs_area_code = 0;
   state->edacs_lcn_count = 0;
   state->edacs_cc_lcn = 0;
   state->edacs_vc_lcn = 0;
   state->edacs_tuned_lcn = -1;
   state->edacs_a_bits = 4;   //  Agency Significant Bits
   state->edacs_f_bits = 4;   //   Fleet Significant Bits
   state->edacs_s_bits = 3;   //Subfleet Significant Bits
   state->edacs_a_shift = 7;  //Calculated Shift for A Bits
   state->edacs_f_shift = 3;  //Calculated Shift for F Bits
   state->edacs_a_mask = 0xF; //Calculated Mask for A Bits
   state->edacs_f_mask = 0xF; //Calculated Mask for F Bits
   state->edacs_s_mask = 0x7; //Calculated Mask for S Bits
 
   //trunking
   memset (state->trunk_lcn_freq, 0, sizeof(state->trunk_lcn_freq));
   memset (state->trunk_chan_map, 0, sizeof(state->trunk_chan_map));
   //allocate max 24-bit address w/ memory with zero fill (termination) for end of strings, import will only copy 98, leaving the terminator intact
   state->group_array = calloc(SDRINT_DSD_GROUPS + 1, sizeof(groupinfo));
   state->group_tally = 0; //is an unsigned int
   state->lcn_freq_count = 0; //number of frequncies imported as an enumerated lcn list
   state->lcn_freq_roll = 0; //needs reset if sync is found?
   state->last_cc_sync_time = time(NULL);
   state->last_vc_sync_time = time(NULL);
   state->last_active_time  = time(NULL);
   state->last_t3_tune_time = time(NULL);
   state->is_con_plus = 0;
 
   //dmr trunking/ncurses stuff
   state->dmr_rest_channel = -1; //init on -1
   state->dmr_mfid = -1; //
   state->dmr_cc_lpcn = 0;
   state->tg_hold = 0;
 
   //new nxdn stuff
   state->nxdn_part_of_frame = 3;
   state->nxdn_ran = 0;
   state->nxdn_sf = 0;
   memset (state->nxdn_sacch_frame_segcrc, 1, sizeof(state->nxdn_sacch_frame_segcrc)); //init on 1, bad CRC all
   state->nxdn_sacch_non_superframe = TRUE;
   memset (state->nxdn_sacch_frame_segment, 1, sizeof(state->nxdn_sacch_frame_segment));
   state->nxdn_alias_block_number = 0;
   memset (state->nxdn_alias_block_segment, 0, sizeof(state->nxdn_alias_block_segment));
   state->nxdn_pn95_seed = 228; //default value
 
   //site/srv/cch info
   state->nxdn_location_site_code = 0;
   state->nxdn_location_sys_code = 0;
   sprintf (state->nxdn_location_category, "%s", " ");
 
   //channel access information
   state->nxdn_rcn = 0;
   state->nxdn_base_freq = 0;
   state->nxdn_step = 0;
   state->nxdn_bw = 0;
 
   //multi-key array
   memset (state->rkey_array, 0, sizeof(state->rkey_array));
   state->keyloader = 0; //keyloader off
 
   //Remus DMR End Call Alert Beep
   state->dmr_end_alert[0] = 0;
   state->dmr_end_alert[1] = 0;
 
   sprintf (state->dmr_branding, "%s", "");
   sprintf (state->dmr_branding_sub, "%s", "");
   sprintf (state->dmr_site_parms, "%s", "");
 
   //initialize unified dmr pdu 'superframe'
   memset (state->dmr_pdu_sf, 0, sizeof (state->dmr_pdu_sf));
   memset (state->data_header_valid, 0, sizeof(state->data_header_valid));
 
   //initialize cap+ bits and block num storage
   memset (state->cap_plus_csbk_bits, 0, sizeof(state->cap_plus_csbk_bits));
   memset (state->cap_plus_block_num, 0, sizeof(state->cap_plus_block_num));
 
   //init confirmed data individual block crc as invalid
   memset (state->data_block_crc_valid, 0, sizeof(state->data_block_crc_valid));
 
   //dmr slco stuff
   memset(state->dmr_cach_fragment, 1, sizeof(state->dmr_cach_fragment));
   state->dmr_cach_counter = 0;
 
   //embedded signalling
   memset(state->dmr_embedded_signalling, 0, sizeof(state->dmr_embedded_signalling));
 
   //dmr talker alias new/fixed stuff
   memset(state->dmr_alias_format, 0, sizeof(state->dmr_alias_format));
   memset(state->dmr_alias_block_len, 0, sizeof(state->dmr_alias_block_len));
   memset(state->dmr_alias_char_size, 0, sizeof(state->dmr_alias_char_size));
   memset(state->dmr_alias_block_segment, 0, sizeof(state->dmr_alias_block_segment));
   memset(state->dmr_embedded_gps, 0, sizeof(state->dmr_embedded_gps));
   memset(state->dmr_lrrp_gps, 0, sizeof(state->dmr_lrrp_gps));
   memset(state->active_channel, 0, sizeof(state->active_channel));
 
   //Generic Talker Alias String
   memset(state->generic_talker_alias, 0, sizeof(state->generic_talker_alias));
 
   //REMUS! multi-purpose call_string
   sprintf (state->call_string[0], "%s", "                     "); //21 spaces
   sprintf (state->call_string[1], "%s", "                     "); //21 spaces
 
   //late entry mi fragments
   memset (state->late_entry_mi_fragment, 0, sizeof (state->late_entry_mi_fragment));
 
   initialize_p25_heuristics(&state->p25_heuristics);
   initialize_p25_heuristics(&state->inv_p25_heuristics);
 
   state->dPMRVoiceFS2Frame.CalledIDOk  = 0;
   state->dPMRVoiceFS2Frame.CallingIDOk = 0;
   memset(state->dPMRVoiceFS2Frame.CalledID, 0, 8);
   memset(state->dPMRVoiceFS2Frame.CallingID, 0, 8);
   memset(state->dPMRVoiceFS2Frame.Version, 0, 8);
 
   sprintf (state->dpmr_caller_id, "%s", "      ");
   sprintf (state->dpmr_target_id, "%s", "      ");
 
   //YSF Fusion Call Strings
   sprintf (state->ysf_tgt, "%s", "          "); //10 spaces
   sprintf (state->ysf_src, "%s", "          "); //10 spaces
   sprintf (state->ysf_upl, "%s", "          "); //10 spaces
   sprintf (state->ysf_dnl, "%s", "          "); //10 spaces
   sprintf (state->ysf_rm1, "%s", "     "); //5 spaces
   sprintf (state->ysf_rm2, "%s", "     "); //5 spaces
   sprintf (state->ysf_rm3, "%s", "     "); //5 spaces
   sprintf (state->ysf_rm4, "%s", "     "); //5 spaces
   memset (state->ysf_txt, 0, sizeof(state->ysf_txt));
   state->ysf_dt = 9;
   state->ysf_fi = 9;
   state->ysf_cm = 9;
 
   //DSTAR Call Strings
   sprintf (state->dstar_rpt1, "%s", "        "); //8 spaces
   sprintf (state->dstar_rpt2, "%s", "        "); //8 spaces
   sprintf (state->dstar_dst,  "%s", "        "); //8 spaces
   sprintf (state->dstar_src,  "%s", "        "); //8 spaces
   sprintf (state->dstar_txt,  "%s", "        "); //8 spaces
   sprintf (state->dstar_gps,  "%s", "        "); //8 spaces
 
   //M17 Storage
   memset (state->m17_lsf, 0, sizeof(state->m17_lsf));
   memset (state->m17_pkt, 0, sizeof(state->m17_pkt));
   state->m17_str_dt = 9;
 
   //misc str storage
  //  sprintf (state->str50a, "%s", "");
   memset (state->str50b, 0, 50*sizeof(char));
   memset (state->str50c, 0, 50*sizeof(char));
 
   state->m17_dst = 0;
   state->m17_src = 0;
   state->m17_can = 0;     //can value that was decoded from signal
   memset(state->m17_dst_csd, 0, sizeof(state->m17_dst_csd));
   memset(state->m17_src_csd, 0, sizeof(state->m17_src_csd));
   sprintf (state->m17_dst_str, "%s", "");
   sprintf (state->m17_src_str, "%s", "");
 
   state->m17_enc = 0;
   state->m17_enc_st = 0;
   memset(state->m17_meta, 0, sizeof(state->m17_meta));
   memset(state->m17_aes_iv, 0, sizeof(state->m17_aes_iv));

   memset(state->m17_text_string, 0, sizeof(state->m17_text_string));
   memset(state->m17_gnss_string, 0, sizeof(state->m17_gnss_string));
   memset(state->m17_data_string, 0, sizeof(state->m17_data_string));
   memset(state->m17_meta_string, 0, sizeof(state->m17_meta_string));
   sprintf (state->m17_text_string, "%s", "");
   sprintf (state->m17_gnss_string, "%s", "");
   sprintf (state->m17_data_string, "%s", "");
   sprintf (state->m17_meta_string, "%s", "");

   state->m17_viterbi_err = 0.0f;
 
   #ifdef USE_CODEC2
   state->codec2_3200 = codec2_create(CODEC2_MODE_3200);
   state->codec2_1600 = codec2_create(CODEC2_MODE_1600);
   #endif
 
   state->dmr_color_code = 16;
   state->dmr_t3_syscode = 0;
 
   //TODO: Test this in different environments before pushing it out
   state->event_history_s = calloc(600, sizeof(Event_History)); //600 items at the size of the Event_History struct

   //debug
  //  fprintf (stderr, "allocated size of event history struct: %ld bytes; \n", 600 * sizeof(Event_History));

   if (state->event_history_s == NULL)
   {
     fprintf (stderr, "memory allocation failure! \n");
   }

   //initialize event history items (0 to 255)
   for (uint8_t i = 0; i < 2; i++)
     init_event_history(&state->event_history_s[i], 0, 255);
 
 } //init_state
 
 void
 liveScanner (dsd_opts * opts, dsd_state * state)
 {
 
   if (opts->floating_point == 1)
   {
 
     if (opts->audio_gain > 50.0f) opts->audio_gain = 50.0f;
     if (opts->audio_gain < 0.0f) opts->audio_gain = 0.0f;
   }
   else if (opts->audio_gain == 0)
   {
     state->aout_gain  = 15.0f;
     state->aout_gainR = 15.0f;
   }
 
 #ifdef USE_RTLSDR
   if(opts->audio_in_type == 3)
   {
     open_rtlsdr_stream(opts);
     opts->rtl_started = 1; //set here so ncurses terminal doesn't attempt to open it again
     // #ifdef __arm__
     // fprintf (stderr, "WARNING: RMS Function is Disabled on ARM Devices (Raspberry Pi) due to High CPU use. \n");
     // fprintf (stderr, "RMS/Squelch Functionality for NXDN, dPMR, EDACS Analog, M17 and Raw Audio Monitor are unavailable and these modes will not function properly. \n");
     // if (opts->monitor_input_audio == 1) opts->monitor_input_audio = 0;
     // opts->rtl_squelch_level = 0;
     // #endif
   }
 #endif
 
 if (opts->use_ncurses_terminal == 1)
 {
   ncursesOpen(opts, state);
 }
 
 if (opts->audio_in_type == 0)
 {
   openPulseInput(opts);
 }
 
 if (opts->audio_out_type == 0)
 {
   openPulseOutput(opts);
 }

  //push a DSD-FME started event so users can see what this section does, and also gives users an idea of when context started
  state->event_history_s[0].Event_History_Items[0].color_pair = 4;
  watchdog_event_datacall (opts, state, 0, 0, "Any decoded voice calls or data calls display here;", 0);
  push_event_history (&state->event_history_s[0]);
  init_event_history (&state->event_history_s[0], 0, 1);
  state->event_history_s[0].Event_History_Items[0].color_pair = 4;
  watchdog_event_datacall (opts, state, 0, 0, "DSD-FME Started and Event History Initialized;", 0);
  push_event_history (&state->event_history_s[0]);
  init_event_history (&state->event_history_s[0], 0, 1);

  if (opts->event_out_file[0] != 0)
  {
    char * timestr = getTimeN(time(NULL));
    char * datestr = getDateN(time(NULL));
    char event_string[2000];
    memset (event_string, 0, sizeof(event_string));
    sprintf (event_string, "%s %s DSD-FME Started and Event History Initialized;", datestr, timestr);
    write_event_to_log_file (opts, state, 0, 0, event_string);
    memset (event_string, 0, sizeof(event_string));
    sprintf (event_string, "%s %s Any decoded voice calls or data calls display here;", datestr, timestr);
    write_event_to_log_file (opts, state, 0, 0, event_string);

    if (timestr != NULL)
    {
      free (timestr);
      timestr = NULL;
    }
    if (datestr != NULL)
    {
      free (datestr);
      datestr = NULL;
    }
  }
 
 //test P25 moto alias by loading in test vectors captured from a system and dumped on forum (see dsd_gps.c)
 // apx_embedded_alias_test_phase1(opts, state); //enable this to run test
 
     while (!exitflag)
     {
 
       noCarrier (opts, state);
       if (state->menuopen == 0)
       {
         state->synctype = getFrameSync (opts, state);
         // recalibrate center/umid/lmid
         state->center = ((state->max) + (state->min)) / 2;
         state->umid = (((state->max) - state->center) * 5 / 8) + state->center;
         state->lmid = (((state->min) - state->center) * 5 / 8) + state->center;
       }
 
 
 
       while (state->synctype != -1)
         {
           processFrame (opts, state);
 
 #ifdef TRACE_DSD
           state->debug_prefix = 'S';
 #endif
 
           // state->synctype = getFrameSync (opts, state);
 
 #ifdef TRACE_DSD
           state->debug_prefix = '\0';
 #endif
 
           // // recalibrate center/umid/lmid
           // state->center = ((state->max) + (state->min)) / 2;
           // state->umid = (((state->max) - state->center) * 5 / 8) + state->center;
           // state->lmid = (((state->min) - state->center) * 5 / 8) + state->center;
           if (state->menuopen == 0)
           {
             state->synctype = getFrameSync (opts, state);
             // recalibrate center/umid/lmid
             state->center = ((state->max) + (state->min)) / 2;
             state->umid = (((state->max) - state->center) * 5 / 8) + state->center;
             state->lmid = (((state->min) - state->center) * 5 / 8) + state->center;
           }
         }
     }
 }
 
