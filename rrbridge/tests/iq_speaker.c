// SPDX-License-Identifier: GPL-2.0-only
/* Headless speaker-bus integration: real IQ demod -> 16 kHz PCM ->
 * the exact client/server mixer with identical left/right output. */
#include <rrbridge/iq.dsp.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <librustyrig/audio.engine.h>
#include <stdlib.h>

#define RF_RATE 240000u
#define RF_CENTER UINT64_C(100012500)
#define VFO_HZ UINT64_C(100000000)
#define TWO_PI 6.2831853071795864769
static void put16(uint8_t *p, int16_t n) {
   uint16_t u = (uint16_t)n;
   p[0] = (uint8_t)u;
   p[1] = (uint8_t)(u >> 8);
}
typedef struct {
   GMutex lock;
   GCond ready;
   bool heard;
   long left, right;
} speaker_check_t;

static void speaker_output(const int16_t *speaker, size_t frames, void *user) {
   speaker_check_t *check = user;
   long left = 0, right = 0;
   assert(frames == 320);
   for (size_t j = 0; j < frames; j++) {
      left += labs(speaker[2 * j]);
      right += labs(speaker[2 * j + 1]);
      assert(speaker[2 * j] == speaker[2 * j + 1]);
   }
   if (left <= 320 * 100) {
      return;
   }
   g_mutex_lock(&check->lock);
   check->left = left;
   check->right = right;
   check->heard = true;
   g_cond_signal(&check->ready);
   g_mutex_unlock(&check->lock);
}

int main(void) {
   speaker_check_t check = {0};
   g_mutex_init(&check.lock);
   g_cond_init(&check.ready);
   rr_audio_engine_t *mix = rr_audio_engine_new(speaker_output, &check);
   assert(mix && rr_audio_engine_add_stream(mix, "local.sdr.A"));
   rr_bridge_iq_dsp_t dsp = {0};
   assert(rr_bridge_iq_dsp_configure(&dsp, RF_RATE, RF_CENTER, VFO_HZ, "AM"));
   /* 25 IQ frames give >80 ms of 16k PCM, enough to prime the
    * actual 20ms production mixer without a running sound card. */
   for (unsigned block = 0; block < 25; block++) {
      rrp_bridge_iq_frame_t frame = {0};
      frame.rate = RF_RATE;
      frame.center_hz = RF_CENTER;
      frame.format = RRP_BRIDGE_IQ_CS16;
      frame.count = RRP_BRIDGE_IQ_SAMPLES;
      for (unsigned j = 0; j < RRP_BRIDGE_IQ_SAMPLES; j++) {
         double t = (double)((size_t)block * RRP_BRIDGE_IQ_SAMPLES + j) / RF_RATE;
         double envelope = 0.5 + 0.3 * sin(TWO_PI * 1000 * t);
         double phase = -TWO_PI * 12500 * t;
         int16_t re = (int16_t)lrint(30000 * envelope * cos(phase));
         int16_t im = (int16_t)lrint(30000 * envelope * sin(phase));
         put16(frame.samples + j * 4u, re);
         put16(frame.samples + j * 4u + 2u, im);
      }
      int16_t mono[RRP_BRIDGE_IQ_SAMPLES];
      size_t n = rr_bridge_iq_dsp_process(&dsp, &frame, mono, RRP_BRIDGE_IQ_SAMPLES);
      if (n) {
         assert(rr_audio_engine_push(mix, "local.sdr.A", mono, n));
      }
   }
   assert(rr_audio_engine_start(mix));
   g_mutex_lock(&check.lock);
   gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
   while (!check.heard && g_cond_wait_until(&check.ready, &check.lock, deadline)) {
   }
   bool heard = check.heard;
   g_mutex_unlock(&check.lock);
   rr_audio_engine_stop(mix);
   assert(heard);
   printf("speaker AM left=%ld right=%ld\n", check.left, check.right);
   assert(check.left > 320 * 100 && check.right == check.left);
   rr_audio_engine_free(mix);
   g_cond_clear(&check.ready);
   g_mutex_clear(&check.lock);
   puts("PASS: native receiver IQ reaches both speaker mixer channels");
   return 0;
}
