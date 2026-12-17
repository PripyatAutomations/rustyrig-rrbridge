/* SPDX-License-Identifier: GPL-2.0-only
 * Kiwi SND stereo/IQ payload -> bridge CS16 (little-endian interleaved I,Q).
 * Stereo SND has the normal 10-byte header plus 10 GPS timestamp bytes.
 * This helper does not demodulate or label stereo PCM as speaker audio. */
#ifndef RRBRIDGE_KIWI_IQ_H
#define RRBRIDGE_KIWI_IQ_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define RR_KIWI_IQ_HEADER 20u

static inline bool rr_kiwi_iq_convert(const uint8_t *packet, size_t length,
                                      size_t offset, size_t pairs, uint8_t *out) {
   if (!packet || !out || length < RR_KIWI_IQ_HEADER + 4u ||
       !(packet[3] & 0x08) || (packet[3] & 0x10) ||
       (length - RR_KIWI_IQ_HEADER) % 4u ||
       offset > (length - RR_KIWI_IQ_HEADER) / 4u ||
       pairs > (length - RR_KIWI_IQ_HEADER) / 4u - offset)
      return false;
   for (size_t i = 0; i < pairs; ++i) {
      const uint8_t *src = packet + RR_KIWI_IQ_HEADER + (offset + i) * 4u;
      if (packet[3] & 0x80) {
         memcpy(out + i * 4u, src, 4u);
      } else {
         out[i * 4u] = src[1];
         out[i * 4u + 1] = src[0];
         out[i * 4u + 2] = src[3];
         out[i * 4u + 3] = src[2];
      }
   }
   return true;
}
#endif
