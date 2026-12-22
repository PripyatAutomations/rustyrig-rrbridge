/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ubersdr.pcm4.h"

static size_t varint(uint8_t *out, uint64_t v) {
   size_t n=0;
   do {
      uint8_t b=(uint8_t)(v&127);
      v>>=7;
      out[n++]=b|(v?128:0);
   } while(v);
   return n;
}
static size_t packet(uint8_t *p,uint32_t rate,uint8_t flags,uint32_t count) {
   memcpy(p,"PCM4",4);p[4]=flags;
   size_t n=5;
   memset(p+n,0,8);n+=8; /* GPS timestamp */
   n+=varint(p+n,count);
   n+=varint(p+n,rate);
   p[n++]=2; /* complex I/Q */
   return n;
}
int main(void) {
   uber_pcm4_t d={0};
   uint8_t pkt[128]={0};
   size_t n=packet(pkt,48000,0xa8,4); /* metadata + count + escape */
   const int16_t iq[]={1000,-500,-1000,500};
   for(unsigned i=0;i<4;i++) {
      pkt[n++]=(uint8_t)iq[i];pkt[n++]=(uint8_t)(iq[i]>>8);
   }
   int16_t out[16]={0};size_t frames=0;
   assert(uber_pcm4_decode(&d,pkt,n,out,16,&frames));
   assert(d.rate==48000 && d.channels==2 && frames==2);
   assert(!memcmp(out,iq,sizeof(iq)));
   uber_pcm4_t saved=d;
   assert(!uber_pcm4_decode(&d,pkt,n-1,out,16,&frames));
   assert(!memcmp(&saved,&d,sizeof(d))); /* invalid packet does not corrupt state */
   memset(&d,0,sizeof(d));
   n=packet(pkt,384000,0xb8,4); /* metadata + count + silence + escape invalid */
   assert(!uber_pcm4_decode(&d,pkt,n,out,16,&frames));
   n=packet(pkt,384000,0x28,4); /* metadata + count, coded zero residuals (not silence) */
   pkt[n++]=0; /* Rice k=0 */
   pkt[n++]=0; /* four unary zero residuals */
   assert(uber_pcm4_decode(&d,pkt,n,out,16,&frames));
   assert(d.rate==384000 && frames==2);
   for (size_t i=0;i<4;i++) assert(out[i]==0);
   /* The next packet uses timestamp delta rather than a fresh header.
    * Count is inherited, like sample rate and channel count. */
   uint8_t next[]={ 'P','C','M','4',0x00, 0x00, 0x00,0x00 };
   assert(uber_pcm4_decode(&d,next,sizeof(next),out,16,&frames));
   for(size_t i=0;i<4;i++) assert(out[i]==0);
   assert(!uber_pcm4_decode(&d,next,sizeof(next)-1,out,16,&frames));
   /* A silence packet has the silence flag and no coded payload. */
   n=packet(pkt,384000,0x38,4);
   assert(uber_pcm4_decode(&d,pkt,n,out,16,&frames));
   assert(frames==2);
   for (size_t i=0;i<4;i++) {
      assert(out[i]==0);
   }
   saved=d;
   pkt[n]=0;
   assert(!uber_pcm4_decode(&d,pkt,n+1,out,16,&frames));
   assert(!memcmp(&saved,&d,sizeof(d)));
   puts("PASS: UberSDR PCM4 native IQ 48/384k, Rice, escape, silence, delta and bounds");
   return 0;
}
