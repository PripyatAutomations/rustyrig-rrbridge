// SPDX-License-Identifier: GPL-2.0-only
#ifndef RRBRIDGE_HTTP_POLICY_H
#define RRBRIDGE_HTTP_POLICY_H
#include <librrprotocol/bridge.sdr.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
/* Never retry 403/429 on the same endpoint automatically. 403 may reflect
 * this IP, not global ext_api availability: do NOT publish a catalog ban. */
static inline bool rr_bridge_http_denied(long status) {
   return status == 403 || status == 429;
}
static inline int rr_bridge_http_status(const char *message) {
   if (!message) return 0;
   const char *p = strstr(message,"WebSocket HTTP handshake rejected (");
   if (!p) return 0;
   p += sizeof("WebSocket HTTP handshake rejected (")-1;
   if (strlen(p)!=4) return 0;
   if (!isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1]) ||
       !isdigit((unsigned char)p[2]) || p[3]!=')') return 0;
   int status=(p[0]-'0')*100+(p[1]-'0')*10+p[2]-'0';
   return status>=100 && status<=599 ? status : 0;
}
static inline const char *rr_bridge_http_label(long status) {
   return status==403 ? "Restricted" : status==429 ? "Rate Limited (Try Later)" : "HTTP error";
}
/* Return true only for a definitive remote HTTP rejection. Emit a bounded,
 * printable message with receiver, bridge and server status. A terminal
 * notification is reserved for the primary audio/control endpoint; the
 * optional spectrum/WF endpoint may fail without ending audio. */
static inline bool rr_bridge_http_report(const rrp_sdr_host_t *host,
   const char *bridge, const char *name, long status,
   const char *upstream, bool primary) {
   if (!rr_bridge_http_denied(status)) return false;
   char clean[169]={0};
   if (upstream) {
      size_t n=0;
      for (const unsigned char *p=(const unsigned char *)upstream; *p && n<sizeof(clean)-1; ++p) {
         clean[n++]=(*p>=32 && *p<127) ? (char)*p : ' ';
      }
   }
   char notice[360];
   snprintf(notice,sizeof(notice), "SDR %.96s bridge=%.24s HTTP %ld %s: %.168s",
      name && *name ? name : "(unnamed)",bridge && *bridge ? bridge : "(unknown)",
      status,rr_bridge_http_label(status),*clean?clean:"remote server rejected request");
   if (host && host->status) host->status(host->user,notice);
   if (host && host->metadata) {
      host->metadata(host->user,"connection.restriction",notice);
      if (primary) host->metadata(host->user,"connection.terminal",notice);
   }
   return true;
}
#endif
