// SPDX-License-Identifier: GPL-2.0-only
/* Experimental, receive-only classic WebSDR bridge.
 * Written independently against public WebSocket/HTTP interoperability
 * descriptions, not by incorporating PA3FWM's proprietary browser client.
 * Explicit operator approval is required for every endpoint.
 *
 * Do not advertise this as validated audio or an RF waterfall. WebSDR
 * operators may forbid nonbrowser clients, and packet profiles vary.
 */
#include <librrprotocol/bridge.sdr.h>
#include <librustyaxe/module.h>
#include <librustyaxe/core.h>
#include <librustyaxe/transport.h>
#include <librustyaxe/transport.wss.h>
#include <librustyaxe/http.client.h>
#include "http.policy.h"
#include "websdr.codec.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>

#define WSDR_MAX_ATTEMPTS 4u
#define WSDR_STALL_US UINT64_C(15000000)
#define WSDR_BACKOFF_US UINT64_C(3000000)

typedef struct {
   rrp_sdr_host_t host;
   rr_transport_t *stream;
   rr_http_async_t *tune_job;
   rr_websdr_audio_t decoder;
   char base[640], stream_url[680], tune_url[850], mode[12], desired_mode[12];
   uint64_t hz, desired_hz, request, last_audio, retry_at, deadline;
   unsigned attempts;
   bool enabled, started, stopped, online, ever_audio, terminal, tune_pending;
   uint64_t received, invalid, unsupported, last_report;
} websdr_receiver;

static const char *setting(websdr_receiver *r, const char *key) {
   return r->host.setting ? r->host.setting(r->host.user, key) : NULL;
}
static void status(websdr_receiver *r, const char *msg) {
   if (r->host.status) r->host.status(r->host.user, msg);
}
static bool enabled(const char *text) {
   return text && (!strcasecmp(text, "yes") || !strcasecmp(text, "true") ||
                   !strcmp(text, "1"));
}
static bool safe_host(const char *host) {
   size_t n = host ? strlen(host) : 0;
   if (!n || n > 253) return false;
   for (size_t i = 0; i < n; ++i) {
      unsigned char c = (unsigned char)host[i];
      if (!isalnum(c) && c != '.' && c != '-') return false;
   }
   return true;
}
static bool safe_path(const char *path) {
   if (!path || !*path) return true;
   size_t n = strlen(path);
   if (n > 100 || path[0] != '/') return false;
   for (size_t i = 0; i < n; ++i) {
      unsigned char c = (unsigned char)path[i];
      if (!isalnum(c) && c != '.' && c != '/' && c != '_' && c != '-') return false;
   }
   return !strstr(path, "..") && !strstr(path, "//");
}
static void state(websdr_receiver *r, bool online) {
   if (r->host.state)
      r->host.state(r->host.user, online, online ? r->hz : 0,
                    online ? r->mode : NULL);
}
static void tune_complete(websdr_receiver *r, bool success) {
   if (r->request && r->host.complete)
      r->host.complete(r->host.user, r->request, success);
   r->request = 0;
}
/* Independent WebSDR-compatible server's query protocol: SSB uses mode=0
 * and passband sign; AM=1, synchronous AM=2, FM=4. The source does
 * not define a distinct CW demodulator, so CW is a narrow USB filter. */
static bool mode_params(const char *name, unsigned *mode,
                        const char **lo, const char **hi) {
   if (!name || !mode || !lo || !hi) return false;
   if (!strcasecmp(name,"USB")) { *mode=0; *lo="0.30"; *hi="2.80"; }
   else if (!strcasecmp(name,"LSB")) { *mode=0; *lo="-2.80"; *hi="-0.30"; }
   else if (!strcasecmp(name,"AM")) { *mode=1; *lo="-4.90"; *hi="4.90"; }
   else if (!strcasecmp(name,"SAM")) { *mode=2; *lo="-4.90"; *hi="4.90"; }
   else if (!strcasecmp(name,"FM") || !strcasecmp(name,"NFM")) {
      *mode=4; *lo="-6.25"; *hi="6.25";
   } else if (!strcasecmp(name,"CW")) {
      *mode=0; *lo="0.30"; *hi="0.70";
   } else return false;
   return true;
}
static bool mode_supported(const char *name) {
   unsigned value; const char *low, *high;
   return mode_params(name,&value,&low,&high);
}
static bool make_tune_url(websdr_receiver *r, uint64_t hz, const char *mode,
                          char *url, size_t capacity) {
   unsigned id; const char *lo, *hi;
   if (!hz || hz > UINT64_C(10000000000) ||
       !mode_params(mode,&id,&lo,&hi)) return false;
   int n = snprintf(url, capacity,
       "%s/~~param?f=%" PRIu64 ".%03" PRIu64
       "&band=0&lo=%s&hi=%s&mode=%u",
       r->base, hz / 1000u, hz % 1000u, lo, hi, id);
   return n > 0 && (size_t)n < capacity;
}
static bool queue_tune(websdr_receiver *r, uint64_t hz, const char *mode) {
   if (r->tune_job || !r->stream ||
       rr_transport_state(r->stream) != RR_TRANSPORT_OPEN ||
       !make_tune_url(r, hz, mode, r->tune_url, sizeof(r->tune_url)))
      return false;
   const char *proxy = setting(r, "proxy");
   rr_http_request_t req = {
      .url = r->tune_url,
      .user_agent = "RustyRig/rrbridge-websdr-experimental",
      .proxy = proxy && *proxy ? proxy : NULL,
      .connect_timeout_ms = 3500, .timeout_ms = 6000,
      .max_body = 8192, .allow_http = true
   };
   r->tune_job = rr_http_async_start(&req);
   if (!r->tune_job) {
      status(r, "WebSDR needs the optional native HTTP backend for tuning");
      return false;
   }
   r->desired_hz = hz;
   snprintf(r->desired_mode, sizeof(r->desired_mode), "%s", mode);
   r->tune_pending = false;
   return true;
}
static void fail(websdr_receiver *r, const char *reason, bool terminal) {
   status(r, reason);
   tune_complete(r, false);
   if (r->online) state(r, false);
   r->online = false;
   r->last_audio = 0;
   if (terminal) {
      r->terminal = true;
      if (r->host.metadata) r->host.metadata(r->host.user, "connection.terminal", reason);
   }
   if (r->stream) rr_transport_close(r->stream);
}
static void publish_audio(websdr_receiver *r, const uint8_t *data, size_t size) {
   if (!data || !size || size > RR_WEBSDR_AUDIO_PACKET_MAX) {
      r->invalid++;
      return;
   }
   int16_t pcm[RR_WEBSDR_AUDIO_SAMPLES];
   size_t count = 0, pos = 0;
   /* A WebSocket message may contain several short control records before
    * one encoded 128-sample frame. Never consume a variable-length frame
    * without an independent framing boundary. */
   while (pos < size) {
      unsigned char tag = data[pos];
      size_t length = size - pos;
      if (tag == 0x81u || tag == 0x82u) length = 3u;
      else if (tag == 0x83u) length = 2u;
      else if (tag == 0x84u) length = 1u;
      else if (tag == 0x80u) length = 129u;
      if (length > size - pos) {
         r->invalid++;
         return;
      }
      rr_websdr_audio_result_t result =
          rr_websdr_audio_packet(&r->decoder, data + pos, length, pcm, &count);
      if (result == RR_WEBSDR_AUDIO_INVALID) {
         r->invalid++;
         return;
      }
      if (result == RR_WEBSDR_AUDIO_UNSUPPORTED) {
         if (!r->unsupported)
            status(r, "WebSDR compressed profile not yet confirmed; audio withheld rather than distorted");
         r->unsupported++;
         return;
      }
      if (result == RR_WEBSDR_AUDIO_FRAME) {
         if (count && r->decoder.sample_rate >= 4000 &&
             r->decoder.sample_rate <= 48000) {
            rrp_sdr_host_emit_pcm16_format(&r->host, pcm, count,
                                           r->decoder.sample_rate, 1);
            r->received += count;
            r->last_audio = mono_us();
            if (!r->online) {
               r->online = r->ever_audio = true;
               state(r, true);
               status(r, "WebSDR experimental PCM arriving; tuning is command-only");
               if (r->host.metadata)
                  r->host.metadata(r->host.user, "tuning.confirmation", "command-only");
            }
         }
         return;
      }
      pos += length;
   }
}
static void websocket(rr_transport_t *transport, enum rr_transport_event event,
                      rr_transport_channel_t *channel, const uint8_t *data,
                      size_t len, void *user) {
   (void)transport; (void)channel;
   websdr_receiver *r = user;
   if (event == RR_TRANSPORT_EVENT_OPEN) {
      r->deadline = mono_us() + WSDR_STALL_US;
      r->tune_pending = true;
      status(r, "WebSDR audio socket open; awaiting supported audio packets");
   } else if (event == RR_TRANSPORT_EVENT_BINARY_MESSAGE) {
      publish_audio(r, data, len);
   } else if (event == RR_TRANSPORT_EVENT_ERROR) {
      char error[192];
      size_t n = data && len ? (len < sizeof(error) ? len : sizeof(error) - 1u) : 0;
      if (n) memcpy(error, data, n);
      error[n] = 0;
      const int status_code = rr_bridge_http_status(error);
      bool denied = rr_bridge_http_report(&r->host, "websdr", r->stream_url,
                                           status_code, error, true);
      fail(r, error[0] ? error : "WebSDR audio transport failed", denied);
   } else if (event == RR_TRANSPORT_EVENT_CLOSE && !r->stopped && !r->terminal) {
      if (r->online) state(r, false);
      r->online = false;
      tune_complete(r, false);
   }
}
static void *websdr_create(const rrp_sdr_host_t *host) {
   websdr_receiver *r = host ? calloc(1, sizeof(*r)) : NULL;
   if (!r) return NULL;
   r->host = *host;
   rr_websdr_audio_init(&r->decoder);
   snprintf(r->mode, sizeof(r->mode), "USB");
   snprintf(r->desired_mode, sizeof(r->desired_mode), "USB");
   r->hz = UINT64_C(7100000);
   return r;
}
static void websdr_destroy(void *ctx) {
   websdr_receiver *r = ctx;
   if (!r) return;
   r->stopped = true;
   if (r->tune_job) rr_http_async_dispose(r->tune_job);
   if (r->stream) {
      rr_transport_close(r->stream);
      rr_transport_poll(r->stream, 0);
      if (rr_transport_state(r->stream) == RR_TRANSPORT_CLOSED)
         rr_transport_wss_release(r->stream);
   }
   free(r);
}
static bool websdr_caps(void *ctx, rrp_sdr_capabilities_t *out) {
   if (!ctx || !out) return false;
   *out = (rrp_sdr_capabilities_t){
      .rx = true, .rx_audio = true, .rx_waterfall = false,
      .rx_min_hz = 1, .rx_max_hz = UINT64_C(10000000000),
      .rx_modes = "USB LSB AM SAM NFM FM CW"
   };
   return true;
}
static bool websdr_start(void *ctx) {
   websdr_receiver *r = ctx;
   if (!r) return false;
   if (!enabled(setting(r, "allow-alternate-client"))) {
      status(r, "Classic WebSDR requires operator permission: set allow-alternate-client=yes for an approved station only");
      if (r->host.metadata)
         r->host.metadata(r->host.user, "connection.terminal", "Operator permission required for alternate client");
      return false;
   }
   const char *host = setting(r, "host");
   const char *secure = setting(r, "secure");
   const char *port = setting(r, "port");
   const char *path = setting(r, "path");
   const char *freq = setting(r, "frequency");
   const char *mode = setting(r, "mode");
   if (!safe_host(host) || !safe_path(path) || (mode && *mode && !mode_supported(mode)))
      return false;
   unsigned long number = 8901;
   if (port && *port) {
      char *end = NULL;
      errno = 0;
      number = strtoul(port, &end, 10);
      if (errno || end == port || *end || number < 1 || number > 65535) return false;
   }
   if (freq && *freq) {
      char *end = NULL;
      errno = 0;
      unsigned long long value = strtoull(freq, &end, 10);
      if (errno || end == freq || *end || !value || value > UINT64_C(10000000000)) return false;
      r->hz = value;
   }
   if (mode && *mode)
      snprintf(r->desired_mode, sizeof(r->desired_mode), "%s", mode);
   bool tls = enabled(secure);
   /* An optional station root is canonicalized before endpoint suffixes. */
   char normalized[104] = {0};
   if (path && *path) {
      snprintf(normalized, sizeof(normalized), "%s", path);
      size_t plen = strlen(normalized);
      while (plen && normalized[plen - 1] == '/')
         normalized[--plen] = 0;
   }
   path = normalized;
   int n = snprintf(r->base, sizeof(r->base), "%s://%s:%lu%s",
                    tls ? "https" : "http", host, number, path ? path : "");
   if (n < 0 || (size_t)n >= sizeof(r->base)) return false;
   n = snprintf(r->stream_url, sizeof(r->stream_url), "%s://%s:%lu%s/~~stream?v=11",
                tls ? "wss" : "ws", host, number, path ? path : "");
   if (n < 0 || (size_t)n >= sizeof(r->stream_url)) return false;
   r->started = true;
   r->enabled = true;
   r->retry_at = 0;
   status(r, "WebSDR experimental receive-only transport selected");
   return true;
}
static void websdr_poll(void *ctx) {
   websdr_receiver *r = ctx;
   if (!r || !r->started || r->stopped || r->terminal) return;
   uint64_t now = mono_us();
   if (!r->stream && r->attempts < WSDR_MAX_ATTEMPTS && now >= r->retry_at) {
      r->attempts++;
      rr_websdr_audio_init(&r->decoder);
      r->ever_audio = false;
      const char *proxy = setting(r, "proxy");
      rr_wss_client_options_proxy_t options = {
         .secure = {.user_agent = "RustyRig/rrbridge-websdr-experimental"},
         .proxy_url = proxy && *proxy ? proxy : NULL
      };
      r->stream = proxy && *proxy ?
         rr_transport_wss_connect_proxy(r->stream_url, &options, websocket, r) :
         rr_transport_wss_connect(r->stream_url,
             (const rr_wss_client_options_t *)&options, websocket, r);
      r->deadline = now + WSDR_STALL_US;
      if (!r->stream) r->retry_at = now + WSDR_BACKOFF_US * r->attempts;
   }
   if (r->stream) {
      rr_transport_poll(r->stream, 0);
      if (rr_transport_state(r->stream) == RR_TRANSPORT_CLOSED) {
         rr_transport_wss_release(r->stream);
         r->stream = NULL;
         r->retry_at = now + WSDR_BACKOFF_US * r->attempts;
      }
   }
   if (r->tune_pending && r->stream &&
       rr_transport_state(r->stream) == RR_TRANSPORT_OPEN &&
       !r->tune_job && !queue_tune(r, r->desired_hz ? r->desired_hz : r->hz, r->desired_mode))
      fail(r, "WebSDR HTTP tuning request failed to start", true);
   if (r->tune_job && rr_http_async_ready(r->tune_job)) {
      rr_http_response_t response = {0};
      bool success = false;
      if (rr_http_async_take(r->tune_job, &response, &success)) {
         r->tune_job = NULL;
         if (!success || response.status < 200 || response.status >= 300) {
            int denied = rr_bridge_http_report(&r->host, "websdr",
                 r->tune_url, response.status,
                 response.error ? response.error : "WebSDR tune request failed", true);
            tune_complete(r, false);
            if (denied) fail(r, "WebSDR station rejected alternate HTTP control", true);
         } else {
            r->hz = r->desired_hz;
            snprintf(r->mode, sizeof(r->mode), "%s", r->desired_mode);
            tune_complete(r, true);
            if (r->online) state(r, true);
         }
         rr_http_response_clear(&response);
      }
   }
   if (r->stream && rr_transport_state(r->stream) == RR_TRANSPORT_OPEN &&
       now > r->deadline && !r->ever_audio)
      fail(r, "WebSDR audio handshake timed out (no supported PCM)", false);
   if (r->online && r->last_audio && now - r->last_audio > WSDR_STALL_US)
      fail(r, "WebSDR audio stalled", false);
   if (r->attempts >= WSDR_MAX_ATTEMPTS && !r->stream && !r->terminal)
      fail(r, "WebSDR experimental receiver retries exhausted", true);
   if (r->host.metadata && (!r->last_report || now - r->last_report >= 1000000)) {
      char value[40];
      snprintf(value, sizeof(value), "%" PRIu64, r->received);
      r->host.metadata(r->host.user, "pcm.samples", value);
      snprintf(value, sizeof(value), "%" PRIu64, r->unsupported);
      r->host.metadata(r->host.user, "pcm.unsupported_frames", value);
      r->last_report = now;
   }
}
static bool websdr_tune(void *ctx, uint64_t hz, const char *mode,
                        char *out, size_t capacity) {
   websdr_receiver *r = ctx;
   if (!r || !mode_supported(mode) || !out || !capacity) return false;
   return make_tune_url(r, hz, mode, out, capacity);
}
static bool websdr_set(void *ctx, uint64_t request, uint64_t hz, const char *mode) {
   websdr_receiver *r = ctx;
   if (!r || !r->started || !request || !mode_supported(mode) ||
       r->request || r->tune_job || !r->stream ||
       rr_transport_state(r->stream) != RR_TRANSPORT_OPEN) return false;
   r->request = request;
   if (!queue_tune(r, hz, mode)) {
      r->request = 0;
      return false;
   }
   return true;
}
static bool websdr_waterfall(void *ctx, bool enabled, unsigned zoom, uint64_t center) {
   (void)ctx; (void)zoom; (void)center;
   /* AF waterfall belongs to the host's audio graph, not the RF endpoint. */
   return !enabled;
}
static const rrp_sdr_driver_t driver = {
   .abi_version = RRP_SDR_ABI_VERSION, .name = "websdr",
   .create = websdr_create, .destroy = websdr_destroy,
   .capabilities = websdr_caps, .start = websdr_start, .poll = websdr_poll,
   .tune = websdr_tune, .set_receiver = websdr_set,
   .set_waterfall = websdr_waterfall
};
rr_module_event_t modexports[] = {{0}};
bool rr_module_init(void) { return rrp_sdr_register(&driver); }
void rr_module_shutdown(void) { rrp_sdr_unregister(&driver); }
