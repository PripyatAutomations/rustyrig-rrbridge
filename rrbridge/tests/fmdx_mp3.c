// SPDX-License-Identifier: GPL-2.0-only
/* Actual FM-DX MP3 -> ffmpeg -> 48 kHz stereo PCM smoke test.
 * The synthetic input has independent L/R tones; no network or radio. */
#include "../module.fmdx.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static uint64_t observed_frames, difference_energy, left_energy, right_energy;
void Log(logpriority_t priority, const char *subsystem, const char *format, ...) {
   (void)priority;
   (void)subsystem;
   (void)format;
}
long long mono_us(void) {
   return g_get_monotonic_time();
}
static void audio_decoded(void *user, const int16_t *samples,
                          size_t frames, unsigned rate, unsigned channels) {
   (void)user;
   assert(rate == 48000 && channels == 2);
   for (size_t i = 0; i < frames; i++) {
      int32_t l = samples[2 * i], r = samples[2 * i + 1];
      left_energy += (uint64_t)((int64_t)l * l);
      right_energy += (uint64_t)((int64_t)r * r);
      difference_energy += (uint64_t)((int64_t)(l - r) * (l - r));
   }
   observed_frames += frames;
}
int main(int argc, char **argv) {
   if (argc != 2) {
      fprintf(stderr, "Usage: test.fmdx_mp3 <synthetic.mp3>\n");
      return 2;
   }
   FILE *source = fopen(argv[1], "rb");
   assert(source);
   fmdx_receiver *r = calloc(1, sizeof(*r));
   assert(r);
   r->decoder_in = r->decoder_out = -1;
   r->host.user = r;
   rrp_sdr_host_set_pcm16_format(r, audio_decoded);
   assert(decoder_start(r));
   uint8_t bytes[4096];
   size_t count;
   while ((count = fread(bytes, 1, sizeof(bytes), source)) > 0) {
      decoder_queue(r, bytes, count);
      assert(!r->dropped_packets);
   }
   assert(!ferror(source));
   fclose(source);
   /* Drive the actual nonblocking decoder and its bounded 20-ms
    * playout queue. Input is finite but the process remains streamable. */
   for (unsigned i = 0; i < 700 && observed_frames < 48000; i++) {
      decoder_flush(r);
      pcm_poll(r);
      pcm_playout(r, (uint64_t)mono_us());
      g_usleep(10000);
      assert(!r->failed && !r->dropped_packets);
   }
   if (observed_frames < 48000) {
      fprintf(stderr, "FM-DX decoder short output: frames=%llu queued_samples=%zu pending_bytes=%zu pcm_input=%llu emitted=%llu dropped=%llu underruns=%llu\n",
              (unsigned long long)observed_frames, r->pcm_used,
              r->pending_len - r->pending_pos,
              (unsigned long long)r->pcm_bytes,
              (unsigned long long)r->pcm_emitted,
              (unsigned long long)r->pcm_dropped,
              (unsigned long long)r->pcm_underruns);
   }
   assert(observed_frames >= 48000 && observed_frames <= 144000);
   assert(left_energy > 100000000u && right_energy > 100000000u);
   assert(difference_energy > 100000000u);
   rrp_sdr_host_set_pcm16_format(NULL, NULL);
   decoder_stop(r);
   free(r);
   printf("PASS: FM-DX ffmpeg decoded %llu stereo frames at 48000 Hz with separate L/R tones\n",
          (unsigned long long)observed_frames);
   return 0;
}
