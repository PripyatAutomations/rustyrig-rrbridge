/* SPDX-License-Identifier: GPL-2.0-only
 * Receive-side UberSDR PCM4 complex I/Q, profile 0 (complex-o16).
 * Matches upstream pcm_v4_header.go and pcm_predictive.go; all samples are
 * signed 16-bit, interleaved I,Q. Decoder state belongs to one WebSocket.
 */
#ifndef RRBRIDGE_UBERSDR_PCM4_H
#define RRBRIDGE_UBERSDR_PCM4_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <limits.h>

#define UBER_PCM4_MAX_SAMPLES 32768u
typedef struct {
   uint64_t timestamp;
   uint32_t rate, count;
   uint8_t channels;
   bool metadata;
   int64_t wr[16], wi[16], hr[128], hi[128], sr[128], si[128];
   unsigned index;
} uber_pcm4_t;

static inline uint16_t uber_pcm4_le16(const uint8_t *p) {
   return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}
static inline uint64_t uber_pcm4_le64(const uint8_t *p) {
   uint64_t v = 0;
   for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (i * 8);
   return v;
}
static inline bool uber_pcm4_uvar(const uint8_t *p,size_t n,size_t *off,uint64_t *out) {
   uint64_t v = 0;
   for (unsigned i = 0; i < 10 && *off < n; ++i) {
      uint8_t b = p[(*off)++];
      if (i == 9 && b > 1) return false;
      v |= (uint64_t)(b & 127) << (7 * i);
      if (!(b & 128)) { *out = v; return true; }
   }
   return false;
}
static inline int64_t uber_pcm4_sign(int64_t v) {
   return (v > 0) - (v < 0);
}
static inline int64_t uber_pcm4_round(int64_t v) {
   /* Round signed Q16 to nearest, ties away from zero. */
   return v < 0 ? -((-v + 32768) >> 16) : (v + 32768) >> 16;
}
static inline int64_t uber_pcm4_leak(int64_t v) {
   return v < 0 ? -((-v) >> 14) : v >> 14;
}
static inline int64_t uber_pcm4_clamp(int64_t x) {
   return x < -(INT64_C(1) << 24) ? -(INT64_C(1) << 24) :
          x > (INT64_C(1) << 24) ? (INT64_C(1) << 24) : x;
}
static inline void uber_pcm4_predict(uber_pcm4_t *d, int64_t *pr, int64_t *pi) {
   int64_t re = 0, im = 0;
   for (unsigned j = 0; j < 16; ++j) {
      unsigned n = d->index - 16 + j;
      re += d->wr[j] * d->hr[n] - d->wi[j] * d->hi[n];
      im += d->wr[j] * d->hi[n] + d->wi[j] * d->hr[n];
   }
   *pr = uber_pcm4_round(re);
   *pi = uber_pcm4_round(im);
}
static inline void uber_pcm4_update(uber_pcm4_t *d, int64_t er, int64_t ei, int64_t x, int64_t y) {
   if (er || ei) {
      int64_t mr = 16 * uber_pcm4_sign(er), mi = 16 * uber_pcm4_sign(ei);
      for (unsigned j = 0; j < 16; ++j) {
         unsigned n = d->index - 16 + j;
         int64_t sr = d->sr[n], si = -d->si[n];
         d->wr[j] = uber_pcm4_clamp(d->wr[j] + mr*sr - mi*si - uber_pcm4_leak(d->wr[j]));
         d->wi[j] = uber_pcm4_clamp(d->wi[j] + mr*si + mi*sr - uber_pcm4_leak(d->wi[j]));
      }
   }
   d->hr[d->index] = x;
   d->hi[d->index] = y;
   d->sr[d->index] = uber_pcm4_sign(x);
   d->si[d->index] = uber_pcm4_sign(y);
   if (++d->index == 128u) {
      memmove(d->hr, d->hr + 112, 16 * sizeof(d->hr[0]));
      memmove(d->hi, d->hi + 112, 16 * sizeof(d->hi[0]));
      memmove(d->sr, d->sr + 112, 16 * sizeof(d->sr[0]));
      memmove(d->si, d->si + 112, 16 * sizeof(d->si[0]));
      d->index = 16;
   }
}
static inline bool uber_pcm4_rice(const uint8_t *p,size_t n,uint32_t count,int32_t *out) {
   if (!n || p[0] > 30) return false;
   unsigned k = p[0];
   uint64_t acc = 0;
   unsigned bits = 0;
   size_t pos = 1;
   for (uint32_t i = 0; i < count; ++i) {
      uint64_t q = 0;
      for (;;) {
         if (!bits) {
            if (pos == n) return false;
            acc = p[pos++];
            bits = 8;
         }
         if (acc & 1u) {
            q++;
            if (q > UINT32_MAX >> k) return false;
            acc >>= 1;
            --bits;
         } else {
            acc >>= 1;
            --bits;
            break;
         }
      }
      uint32_t rem = 0;
      for (unsigned j = 0; j < k; ++j) {
         if (!bits) {
            if (pos == n) return false;
            acc = p[pos++];
            bits = 8;
         }
         rem |= (uint32_t)(acc & 1u) << j;
         acc >>= 1;
         --bits;
      }
      uint32_t v = ((uint32_t)q << k) | rem;
      out[i] = (int32_t)(v >> 1) ^ -(int32_t)(v & 1);
   }
   return true;
}

/* 1 = decoded, 0 = invalid or unsupported; successful frames mutate state.
 * Caller provides UBER_PCM4_MAX_SAMPLES int16 storage; count includes I+Q. */
static inline bool uber_pcm4_decode(uber_pcm4_t *d, const uint8_t *p, size_t n,
                                   int16_t *output, size_t capacity, size_t *frames) {
   if (!d || !p || !output || !frames || n < 6 ||
       memcmp(p, "PCM4", 4)) return false;
   uint8_t flags = p[4];
   if ((flags & 7u) != 0 || ((flags & 0x90u) == 0x90u)) return false;
   bool meta = (flags & 0x20u) != 0, escape = (flags & 0x80u) != 0,
        silent = (flags & 0x10u) != 0;
   uber_pcm4_t next = *d;
   if (!next.index) next.index = 16;
   size_t off = 5;
   if (meta) {
      if (n - off < 8) return false;
      next.timestamp = uber_pcm4_le64(p + off);
      off += 8;
   } else {
      uint64_t delta;
      if (!next.metadata || !uber_pcm4_uvar(p,n,&off,&delta)) return false;
      int64_t signed_delta = (int64_t)(delta >> 1) ^ -(int64_t)(delta & 1);
      next.timestamp = (uint64_t)((int64_t)next.timestamp + signed_delta);
   }
   if (flags & 0x08u) {
      uint64_t count;
      if (!uber_pcm4_uvar(p,n,&off,&count) || count > UBER_PCM4_MAX_SAMPLES)
         return false;
      next.count = (uint32_t)count;
   }
   if (meta) {
      uint64_t rate;
      if (!uber_pcm4_uvar(p,n,&off,&rate) || off >= n ||
          (rate != 12000 && rate != 48000 && rate != 96000 &&
           rate != 192000 && rate != 384000) || p[off++] != 2) return false;
      next.rate = (uint32_t)rate;
      next.channels = 2;
      next.metadata = true;
   }
   if (flags & 0x40u) {
      if (n - off < 4) return false;
      off += 4;
   }
   if (!next.metadata || !next.count || next.count % 2 || next.count > capacity)
      return false;
   int32_t errors[UBER_PCM4_MAX_SAMPLES];
   if (silent) {
      if (off != n) return false;
      memset(output, 0, next.count * sizeof(*output));
   } else if (escape) {
      if (n - off != (size_t)next.count * 2u) return false;
      for (uint32_t i = 0; i < next.count; ++i)
         output[i] = (int16_t)uber_pcm4_le16(p + off + i*2u);
   } else if (!uber_pcm4_rice(p + off, n - off, next.count, errors)) {
      return false;
   }
   for (uint32_t i = 0; i < next.count; i += 2) {
      int64_t pr, pi;
      uber_pcm4_predict(&next, &pr, &pi);
      int64_t x, y, er, ei;
      if (silent || escape) {
         x = output[i];
         y = output[i+1];
         er = x - pr;
         ei = y - pi;
      } else {
         er = errors[i];
         ei = errors[i+1];
         x = er + pr;
         y = ei + pi;
         output[i] = (int16_t)x;
         output[i+1] = (int16_t)y;
      }
      uber_pcm4_update(&next, er, ei, x, y);
   }
   *frames = next.count / 2;
   *d = next;
   return true;
}
#endif
