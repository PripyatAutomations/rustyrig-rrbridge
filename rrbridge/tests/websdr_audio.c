// SPDX-License-Identifier: GPL-2.0-only
/* Offline deterministic WebSDR packet parser coverage. No server needed. */
#include "../websdr.codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

int main(void) {
   rr_websdr_audio_t state;
   int16_t pcm[RR_WEBSDR_AUDIO_SAMPLES];
   size_t frames = 1234;
   rr_websdr_audio_init(&state);
   assert(state.sample_rate == 8000 && !state.gain_valid);

   const uint8_t rate[] = {0x81, 0x2e, 0xe0}; /* 12000 Hz */
   assert(rr_websdr_audio_packet(&state, rate, sizeof(rate), pcm, &frames) ==
          RR_WEBSDR_AUDIO_CONTROL);
   assert(state.sample_rate == 12000 && frames == 0);
   const uint8_t invalid_rate[] = {0x81, 0, 1};
   assert(rr_websdr_audio_packet(&state, invalid_rate, sizeof(invalid_rate), pcm, &frames) ==
          RR_WEBSDR_AUDIO_INVALID);
   assert(state.sample_rate == 12000);
   const uint8_t scale[] = {0x82, 0, 1};
   const uint8_t mode[] = {0x83, 16};
   assert(rr_websdr_audio_packet(&state, scale, sizeof(scale), pcm, &frames) ==
          RR_WEBSDR_AUDIO_CONTROL);
   assert(rr_websdr_audio_packet(&state, mode, sizeof(mode), pcm, &frames) ==
          RR_WEBSDR_AUDIO_CONTROL);

   uint8_t a[1 + RR_WEBSDR_AUDIO_SAMPLES] = {0x80};
   memset(a + 1, 0xd5, RR_WEBSDR_AUDIO_SAMPLES);
   a[2] = 0x55;
   assert(rr_websdr_audio_packet(&state, a, sizeof(a), pcm, &frames) ==
          RR_WEBSDR_AUDIO_FRAME);
   assert(frames == 128 && pcm[0] == 8 && pcm[1] == -8);
   uint8_t zero[] = {0x84};
   assert(rr_websdr_audio_packet(&state, zero, sizeof(zero), pcm, &frames) ==
          RR_WEBSDR_AUDIO_FRAME);
   assert(frames == 128);
   for (unsigned i = 0; i < frames; i++) assert(pcm[i] == 0);

   const uint8_t no_gain[] = {0xf1, 0, 0, 0};
   assert(rr_websdr_audio_packet(&state, no_gain, sizeof(no_gain), pcm, &frames) ==
          RR_WEBSDR_AUDIO_UNSUPPORTED);
   assert(frames == 0);
   const uint8_t short_compressed[] = {0x90, 0};
   assert(rr_websdr_audio_packet(&state, short_compressed, sizeof(short_compressed), pcm, &frames) ==
          RR_WEBSDR_AUDIO_INVALID);
   assert(!state.gain_valid);

   /* A valid bound-checked compressed all-zero symbol stream. This is
    * a synthetic parser fixture, not a known-good real radio frame. */
   uint8_t compressed[512] = {0x90};
   assert(rr_websdr_audio_packet(&state, compressed, sizeof(compressed), pcm, &frames) ==
          RR_WEBSDR_AUDIO_FRAME);
   assert(frames == 128 && state.gain_valid && state.gain == 5);
   for (unsigned i = 0; i < frames; i++) assert(pcm[i] == 0);
   uint8_t with_meter[512] = {0xf1, 0x42, 0};
   assert(rr_websdr_audio_packet(&state, with_meter, sizeof(with_meter), pcm, &frames) ==
          RR_WEBSDR_AUDIO_FRAME);
   assert(frames == 128 && state.smeter == 0x142);

   assert(rr_websdr_audio_packet(&state, NULL, 1, pcm, &frames) ==
          RR_WEBSDR_AUDIO_INVALID);
   assert(rr_websdr_audio_packet(&state, compressed,
                                 RR_WEBSDR_AUDIO_PACKET_MAX + 1, pcm, &frames) ==
          RR_WEBSDR_AUDIO_INVALID);
   /* Short/truncated frames must never read past their source buffer or
    * commit partial predictor state; run under ASan/UBSan when available. */
   for (unsigned n = 1; n < 70; n++) {
      rr_websdr_audio_t copy = state;
      uint8_t packet[70] = {0x90};
      rr_websdr_audio_result_t result =
          rr_websdr_audio_packet(&state, packet, n, pcm, &frames);
      assert(result == RR_WEBSDR_AUDIO_INVALID);
      assert(!memcmp(state.predictors, copy.predictors, sizeof(copy.predictors)));
      assert(!memcmp(state.delays, copy.delays, sizeof(copy.delays)));
   }
   puts("PASS: WebSDR bounded 128-sample A-law/control/compressed packet decoding");
   return 0;
}
