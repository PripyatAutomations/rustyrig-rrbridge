// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRBRIDGE_KIWI_RETRY_H
#define RRBRIDGE_KIWI_RETRY_H
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
/* Parse the exact rejection text supplied by librustyaxe's HTTP upgrade.
 * Do not classify an arbitrary receiver message as an HTTP response. */
static inline int rr_kiwi_http_rejection(const char *reason) {
   static const char prefix[] = "WebSocket HTTP handshake rejected (";
   if (!reason) return 0;
   const char *p = strstr(reason,prefix);
   if (!p) return 0;
   p += sizeof(prefix)-1;
   /* A transport-supplied status must be exactly NNN), not a prefix. */
   if (strlen(p)!=4 || p[3]!=')') return 0;
   for(int i=0;i<3;i++) if (p[i]<'0' || p[i]>'9') return 0;
   int code=(p[0]-'0')*100+(p[1]-'0')*10+(p[2]-'0');
   return code>=100 && code<=599 ? code : 0;
}
static inline bool rr_kiwi_terminal_http_status(int code) {
   /* Explicit denied/blocked/rate-limited: user action, never reconnect
    * automatically to try another IP or force a rate-limit window. */
   return code==401 || code==403 || code==407 || code==423 ||
          code==429 || code==451;
}
static inline bool rr_kiwi_retryable_http_status(int code) {
   return code==408 || code==425 || code==500 || code==502 ||
          code==503 || code==504;
}
static inline unsigned rr_kiwi_retry_seconds(unsigned failures) {
   /* Progressive delay after an established connection drops; cap at 5m.
    * A refused TCP connection by itself does NOT prove an IP-level ban. */
   if (failures>=7) return 300;
   return 1u << failures;
}
#endif
