// SPDX-License-Identifier: GPL-2.0-only
/* Experimental PA3FWM-compatible WebSDR audio packet parser.
 * Independent C implementation from publicly described on-wire behavior.
 * No proprietary WebSDR JavaScript or FIR coefficients are distributed.
 *
 * This parser MUST NOT be presented as validated against a station until
 * an operator-approved captured fixture establishes sample fidelity.
 */
#ifndef RRBRIDGE_WEBSDR_CODEC_H
#define RRBRIDGE_WEBSDR_CODEC_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <limits.h>

#define RR_WEBSDR_AUDIO_SAMPLES 128u
#define RR_WEBSDR_AUDIO_PACKET_MAX 8192u
typedef struct {
   int32_t predictors[20], delays[20], integrator;
   uint16_t scale;
   uint8_t mode, gain;
   unsigned sample_rate;
   bool gain_valid, scale_valid;
   unsigned long compressed, alaw, malformed, unsupported;
   int smeter;
} rr_websdr_audio_t;

/* Values other than AUDIO are control packets or unusable without an
 * established compressed gain. Never make up PCM for these packets. */
typedef enum {
   RR_WEBSDR_AUDIO_INVALID = -1,
   RR_WEBSDR_AUDIO_CONTROL = 0,
   RR_WEBSDR_AUDIO_FRAME = 1,
   RR_WEBSDR_AUDIO_UNSUPPORTED = 2
} rr_websdr_audio_result_t;

static inline int16_t rr_websdr_clamp16(int64_t x) {
   return (int16_t)(x > INT16_MAX ? INT16_MAX : x < INT16_MIN ? INT16_MIN : x);
}
static inline void rr_websdr_audio_init(rr_websdr_audio_t *d) {
   memset(d, 0, sizeof(*d));
   d->sample_rate = 8000;
}
static inline void rr_websdr_audio_reset_prediction(rr_websdr_audio_t *d) {
   memset(d->predictors, 0, sizeof(d->predictors));
   memset(d->delays, 0, sizeof(d->delays));
   d->integrator = 0;
}
/* ITU-T G.711 A-law, independent of WebSDR's proprietary decoder. */
static inline int16_t rr_websdr_alaw(uint8_t x) {
   x ^= 0x55u;
   int magnitude = ((int)(x & 15u) << 4) + 8;
   const int exponent = (x >> 4) & 7;
   if (exponent) magnitude = (magnitude + 0x100) << (exponent - 1);
   return (int16_t)((x & 0x80u) ? magnitude : -magnitude);
}
static inline uint32_t rr_websdr_bits32(const uint8_t *src, size_t size,
                                          size_t bitpos) {
   size_t offset = bitpos / 8u;
   unsigned shift = (unsigned)(bitpos & 7u);
   uint64_t bits = 0;
   for (unsigned i = 0; i < 5; ++i)
      bits = (bits << 8) | (offset + i < size ? src[offset + i] : 0u);
   return (uint32_t)((bits >> (8u - shift)) & UINT32_MAX);
}
static inline int32_t rr_websdr_i32(int64_t value) {
   /* Avoid implementation-defined out-of-range signed conversions on
    * targets with nonstandard integer representations. */
   uint32_t u = (uint32_t)(uint64_t)value;
   return u <= INT32_MAX ? (int32_t)u : (int32_t)((int64_t)u - UINT64_C(4294967296));
}
static inline int64_t rr_websdr_shr(int64_t v, unsigned shift) {
   /* Arithmetic right shift, defined for negative values as floor. */
   if (v >= 0) return v >> shift;
   return -(((-v) + ((INT64_C(1) << shift) - 1)) >> shift);
}
static inline bool rr_websdr_compressed(rr_websdr_audio_t *d,
                                         const uint8_t *src, size_t size,
                                         size_t start_bit, unsigned gain,
                                         int16_t output[RR_WEBSDR_AUDIO_SAMPLES]) {
   /* The documented variable-length residuals are packed MSB-first.
    * Reject missing payload bits rather than reading into the next frame. */
   if (!src || size > RR_WEBSDR_AUDIO_PACKET_MAX || gain < 1 || gain > 7)
      return false;
   static const unsigned quant_limit[8] = {999, 999, 8, 4, 2, 1, 99, 99};
   int32_t predictors[20], delays[20], accumulator = d->integrator;
   memcpy(predictors, d->predictors, sizeof(predictors));
   memcpy(delays, d->delays, sizeof(delays));
   size_t bit = start_bit;
   const unsigned feedback = (d->mode & 16u) ? 12u : 14u;
   for (unsigned n = 0; n < RR_WEBSDR_AUDIO_SAMPLES; ++n) {
      if (bit >= size * 8u) return false;
      uint32_t word = rr_websdr_bits32(src, size, bit);
      unsigned zeros = 0, bound = 15u - gain;
      while (!(word & UINT32_C(0x80000000)) && zeros < bound) {
         word <<= 1;
         ++zeros;
      }
      unsigned magnitude = zeros, consumed = zeros;
      if (zeros < bound) {
         consumed++;
         word <<= 1;
      } else {
         magnitude = word >> 24;
         consumed += 8u;
         word <<= 8;
      }
      unsigned scale_shift = (magnitude >= quant_limit[gain]) +
                             (magnitude >= quant_limit[gain - 1]);
      if (scale_shift >= gain) scale_shift = gain - 1;
      int64_t residual = ((word >> 16) >> (17u - gain)) & (UINT32_MAX << scale_shift);
      residual += (int64_t)magnitude << (gain - 1);
      if (word & (UINT32_C(1) << (32u - gain + scale_shift))) {
         residual |= (INT64_C(1) << scale_shift) - 1;
         residual = ~residual;
      }
      size_t used = consumed + gain - scale_shift;
      if (used > size * 8u - bit) return false;
      bit += used;
      /* The on-wire predictor is a wrapping 32-bit accumulator. Sum in
       * unsigned arithmetic so malicious frames cannot overflow int64_t. */
      uint32_t correlation_bits = 0;
      for (unsigned i = 0; i < 20; ++i)
         correlation_bits += (uint32_t)((uint64_t)(uint32_t)predictors[i] *
                                        (uint32_t)delays[i]);
      int64_t correlation = rr_websdr_shr(rr_websdr_i32(correlation_bits), 12);
      int64_t scaled = residual * d->scale + d->scale / 2;
      int64_t feedback_sample = rr_websdr_shr(scaled, 4);
      for (int i = 19; i >= 0; --i) {
         int64_t updated = (int64_t)predictors[i] -
             rr_websdr_shr(predictors[i], 7) +
             rr_websdr_shr((int64_t)delays[i] * feedback_sample, feedback);
         predictors[i] = rr_websdr_i32(updated);
         if (i) delays[i] = delays[i - 1];
      }
      delays[0] = rr_websdr_i32(correlation + scaled);
      int64_t sample = (int64_t)delays[0] + rr_websdr_shr(accumulator, 4);
      output[n] = rr_websdr_clamp16(sample);
      accumulator = (d->mode & 16u) ? 0 :
                    rr_websdr_i32((int64_t)accumulator + rr_websdr_shr((int64_t)delays[0], 3));
   }
   memcpy(d->predictors, predictors, sizeof(predictors));
   memcpy(d->delays, delays, sizeof(delays));
   d->integrator = accumulator;
   d->compressed++;
   return true;
}
static inline rr_websdr_audio_result_t rr_websdr_audio_packet(
      rr_websdr_audio_t *d, const uint8_t *src, size_t size,
      int16_t output[RR_WEBSDR_AUDIO_SAMPLES], size_t *produced) {
   if (produced) *produced = 0;
   if (!d || !src || !size || size > RR_WEBSDR_AUDIO_PACKET_MAX ||
       !output || !produced) return RR_WEBSDR_AUDIO_INVALID;
   const uint8_t type = src[0];
   if (type == 0x81u) {
      if (size < 3) goto invalid;
      unsigned rate = (unsigned)src[1] * 256u + src[2];
      if (rate < 4000 || rate > 48000) goto invalid;
      d->sample_rate = rate;
      return RR_WEBSDR_AUDIO_CONTROL;
   }
   if (type == 0x82u) {
      if (size < 3) goto invalid;
      d->scale = (uint16_t)((unsigned)src[1] * 256u + src[2]);
      d->scale_valid = true;
      return RR_WEBSDR_AUDIO_CONTROL;
   }
   if (type == 0x83u) {
      if (size < 2) goto invalid;
      d->mode = src[1];
      return RR_WEBSDR_AUDIO_CONTROL;
   }
   if (type == 0x84u) {
      rr_websdr_audio_reset_prediction(d);
      memset(output, 0, RR_WEBSDR_AUDIO_SAMPLES * sizeof(*output));
      *produced = RR_WEBSDR_AUDIO_SAMPLES;
      return RR_WEBSDR_AUDIO_FRAME;
   }
   if (type == 0x80u) {
      if (size < 1u + RR_WEBSDR_AUDIO_SAMPLES) goto invalid;
      rr_websdr_audio_reset_prediction(d);
      for (size_t i = 0; i < RR_WEBSDR_AUDIO_SAMPLES; i++)
         output[i] = rr_websdr_alaw(src[i + 1]);
      *produced = RR_WEBSDR_AUDIO_SAMPLES;
      d->alaw++;
      return RR_WEBSDR_AUDIO_FRAME;
   }
   if (type >= 0x90u && type <= 0xdfu) {
      unsigned gain = 14u - (type >> 4);
      if (!d->scale_valid) {
         d->unsupported++;
         return RR_WEBSDR_AUDIO_UNSUPPORTED;
      }
      if (!rr_websdr_compressed(d, src, size, 4u, gain, output)) goto invalid;
      d->gain = (uint8_t)gain;
      d->gain_valid = true;
      *produced = RR_WEBSDR_AUDIO_SAMPLES;
      return RR_WEBSDR_AUDIO_FRAME;
   }
   if (type >= 0xf0u) {
      if (size < 4) goto invalid;
      d->smeter = ((type & 15u) << 8) | src[1];
      /* Combined S-meter frames depend on a prior predictor/gain setup.
       * Never invent gain for a first packet; that creates loud garbage. */
      if (!d->gain_valid || !d->scale_valid) {
         d->unsupported++;
         return RR_WEBSDR_AUDIO_UNSUPPORTED;
      }
      if (!rr_websdr_compressed(d, src + 3, size - 3u, 1u, d->gain, output))
         goto invalid;
      *produced = RR_WEBSDR_AUDIO_SAMPLES;
      return RR_WEBSDR_AUDIO_FRAME;
   }
   d->unsupported++;
   return RR_WEBSDR_AUDIO_UNSUPPORTED;
invalid:
   d->malformed++;
   return RR_WEBSDR_AUDIO_INVALID;
}
#endif
