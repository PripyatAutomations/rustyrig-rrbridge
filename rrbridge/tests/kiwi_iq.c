/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../kiwi.iq.h"

int main(void) {
   uint8_t snd[28] = {'S','N','D',0x08};
   uint8_t out[8] = {0};
   /* Two big-endian IQ pairs follow the ten-byte GPS timing header. */
   const uint8_t pairs[] = {0x12,0x34,0x80,0x01,0xff,0xfe,0x00,0x05};
   memcpy(snd + 20,pairs,sizeof(pairs));
   assert(rr_kiwi_iq_convert(snd,sizeof(snd),0,2,out));
   const uint8_t expected[] = {0x34,0x12,0x01,0x80,0xfe,0xff,0x05,0x00};
   assert(!memcmp(out,expected,sizeof(out)));
   assert(rr_kiwi_iq_convert(snd,sizeof(snd),1,1,out));
   assert(!memcmp(out,expected+4,4));
   assert(!rr_kiwi_iq_convert(snd,sizeof(snd)-1,0,2,out));
   assert(!rr_kiwi_iq_convert(snd,sizeof(snd),2,1,out));
   assert(!rr_kiwi_iq_convert(snd,3,0,1,out));
   snd[3]=0x88; /* Little-endian payload, no swap. */
   assert(rr_kiwi_iq_convert(snd,sizeof(snd),0,2,out));
   assert(!memcmp(out,pairs,sizeof(out)));
   snd[3]=0x98; /* Compressed and stereo is unsupported. */
   assert(!rr_kiwi_iq_convert(snd,sizeof(snd),0,2,out));
   snd[3]=0x00; /* Never label mono PCM as IQ. */
   assert(!rr_kiwi_iq_convert(snd,sizeof(snd),0,2,out));
   puts("PASS: Kiwi raw IQ stereo parsing, endian conversion and bounds");
   return 0;
}
