// SPDX-License-Identifier: GPL-2.0-only
#include "../http.policy.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static char last_status[512],last_terminal[512],last_restriction[512];
static unsigned emitted;
static void status(void *user,const char *msg) {
   (void)user;snprintf(last_status,sizeof(last_status),"%s",msg);
}
static void metadata(void *user,const char *key,const char *val) {
   (void)user;emitted++;
   if(!strcmp(key,"connection.terminal"))snprintf(last_terminal,sizeof(last_terminal),"%s",val);
   if(!strcmp(key,"connection.restriction"))snprintf(last_restriction,sizeof(last_restriction),"%s",val);
}
int main(void) {
   rrp_sdr_host_t host={.status=status,.metadata=metadata};
   assert(rr_bridge_http_status("WebSocket HTTP handshake rejected (403)")==403);
   assert(rr_bridge_http_status("WebSocket HTTP handshake rejected (429)")==429);
   assert(!rr_bridge_http_status("WebSocket TCP connect failed"));
   assert(!rr_bridge_http_status("WebSocket HTTP handshake rejected (4)"));
   assert(rr_bridge_http_denied(403));
   assert(rr_bridge_http_denied(429));
   assert(!rr_bridge_http_denied(500));
   assert(rr_bridge_http_report(&host,"openwebrx","Test SDR",403,
      "WebSocket HTTP handshake rejected (403)",true));
   assert(strstr(last_status,"Test SDR")&&strstr(last_status,"bridge=openwebrx"));
   assert(strstr(last_status,"HTTP 403 Restricted"));
   assert(strstr(last_terminal,"HTTP 403"));
   assert(emitted==2);
   emitted=0;last_terminal[0]=0;
   assert(rr_bridge_http_report(&host,"kiwi","Test SDR",429,
       "Too Many Requests\r\n\n",false));
   assert(strstr(last_status,"HTTP 429 Rate Limited (Try Later)"));
   assert(strstr(last_restriction,"Too Many Requests"));
   assert(!last_terminal[0]);assert(emitted==1);
   emitted=0;
   assert(!rr_bridge_http_report(&host,"fmdx","Test SDR",503,"Unavailable",true));
   assert(emitted==0);
   puts("PASS: bounded 403/429 alerts carry SDR, bridge, status, safe upstream text");
   return 0;
}
