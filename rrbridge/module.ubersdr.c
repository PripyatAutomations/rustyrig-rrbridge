// SPDX-License-Identifier: GPL-2.0-only
/* UberSDR receive-only protocol v4: Opus demodulation and lossless PCM4 IQ.
 * See madpsy/ka9q_ubersdr clients/iq-recorder/pcm_v4_stream.go.
 * No transmitted audio, browser runtime, or external audio player. */
#include <librrprotocol/bridge.sdr.h>
#include "http.policy.h"
#include <librrprotocol/bridge.media.h>
#include <librrprotocol/bridge.iq.h>
#include "ubersdr.pcm4.h"
#include <librustyaxe/core.h>
#include <librustyaxe/module.h>
#include <librustyaxe/transport.wss.h>
#include <librustyaxe/transport.h>
#include <librustyaxe/json.h>
#include <glib.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#ifdef _WIN32
#include <windows.h>
#define dlopen(name, flags) ((void *)LoadLibraryA("libopus-0.dll"))
#define dlsym(handle, symbol) ((void *)GetProcAddress((HMODULE)(handle), symbol))
#define dlclose(handle) FreeLibrary((HMODULE)(handle))
#define RTLD_NOW 0
#define RTLD_LOCAL 0
#else
#include <dlfcn.h>
#endif
#include <librustyaxe/http.client.h>
#include <zlib.h>
#include <rrbridge/spectrum.row.h>

#define UBER_RETRIES 5
#define UBER_MAX_FRAME (64u * 1024u)
#define UBER_SPEC_MAX_BINS 8192u
#define UBER_SPEC_CEILING_HZ 60000000.0
#define UBER_SPEC_INITIAL_BIN_HZ 2500.0
#define UBER_SPEC_MIN_BIN_HZ 2.0
#define UBER_SPEC_RETRIES 4u
typedef struct {
   rrp_sdr_host_t host;
   rr_transport_t *ws,*spectrum_ws;
   rr_http_async_t *registration_job;
   char registration_url[512], registration_body[256], registration_reply[4096];
   size_t registration_length;
   bool registered;
   char url[1024], spectrum_url[1024], mode[16], wanted_mode[16];
   uint64_t frequency, wanted, request, deadline, retry, last_audio, last_ts;
   unsigned attempts, rate, channels;
   uint64_t audio_packets, decoded_samples, iq_packets, iq_frames, binary_packets, ws_disconnects;
   uber_pcm4_t iq_decoder;
   uint64_t connection_started, last_report, last_ping;
   unsigned pings_sent, pongs_seen;
   bool started, stopping, online, metadata, failed;
   bool registration_denied, terminal_reported, http_denied, spectrum_denied;
   bool waterfall_enabled, waterfall_ready;
   unsigned waterfall_zoom, waterfall_attempts, spectrum_bins;
   uint64_t waterfall_center, waterfall_retry, waterfall_sent_at, waterfall_rows;
   uint64_t spectrum_probe_at;
   double bin_bandwidth, max_bin_bandwidth, requested_bin_bandwidth, probe_bin_bandwidth;
   bool spectrum_configured, spectrum_probe_done;
   uint8_t spectrum_data[UBER_SPEC_MAX_BINS];
   void *opus_lib, *opus;
   void *(*opus_create)(int,int,int *);
   int (*opus_decode)(void *, const unsigned char *, int, short *, int, int);
   void (*opus_destroy)(void *);
} uber;
static uint64_t le64(const uint8_t *p) {
   uint64_t n=0;
   for (unsigned i=0;i<8;i++) n |= (uint64_t)p[i] << (8*i);
   return n;
}
static bool uvar(const uint8_t *data,size_t len,size_t *off,uint64_t *out) {
   uint64_t v=0;
   for (unsigned i=0;i<10;i++) {
      if (*off>=len) return false;
      unsigned char b=data[(*off)++];
      if (i==9 && b>1) return false;
      v |= (uint64_t)(b&127) << (i*7);
      if (!(b&128)) { *out=v; return true; }
   }
   return false;
}
static bool valid_rate(unsigned rate) {
   return rate==8000 || rate==12000 || rate==16000 || rate==24000 || rate==48000;
}
static bool valid_mode(const char *mode) {
   return mode && (!strcasecmp(mode,"USB") || !strcasecmp(mode,"LSB") ||
      !strcasecmp(mode,"AM") || !strcasecmp(mode,"SAM") ||
      !strcasecmp(mode,"FM") || !strcasecmp(mode,"NFM") ||
      !strcasecmp(mode,"CW") || !strcasecmp(mode,"CWN") ||
      !strcasecmp(mode,"CWU") || !strcasecmp(mode,"CWL") ||
      !strcasecmp(mode,"IQ") || !strcasecmp(mode,"IQ48") ||
      !strcasecmp(mode,"IQ96") || !strcasecmp(mode,"IQ192") || !strcasecmp(mode,"IQ384"));
}
/* Use the same per-mode passband for initial connect and live retunes. */
static bool uber_iq_mode(const char *mode) {
   return mode && (!strcasecmp(mode,"IQ") || !strcasecmp(mode,"IQ48") ||
      !strcasecmp(mode,"IQ96") || !strcasecmp(mode,"IQ192") ||
      !strcasecmp(mode,"IQ384"));
}
static unsigned uber_iq_rate(const char *mode) {
   if (!strcasecmp(mode,"IQ384")) return 384000;
   if (!strcasecmp(mode,"IQ192")) return 192000;
   if (!strcasecmp(mode,"IQ96")) return 96000;
   if (!strcasecmp(mode,"IQ48")) return 48000;
   return 12000;
}
static void uber_passband(const char *mode,int *lo,int *hi) {
   if (uber_iq_mode(mode)) {
      int half = (int)uber_iq_rate(mode)/2;
      *lo = -half;
      *hi = half;
      return;
   }
   const bool lsb=!strcasecmp(mode,"LSB");
   const bool wide=!strcasecmp(mode,"AM") || !strcasecmp(mode,"SAM") ||
                   !strcasecmp(mode,"FM") || !strcasecmp(mode,"NFM");
   const bool cwl=!strcasecmp(mode,"CWL") || !strcasecmp(mode,"CWN");
   const bool cwu=!strcasecmp(mode,"CWU") || !strcasecmp(mode,"CW");
   *lo=lsb ? -2700 : wide ? -4000 : cwl ? -600 : 100;
   *hi=lsb ? -100 : cwu ? 600 : cwl ? -100 : wide ? 4000 : 2700;
}
static const char *setting(uber *r,const char *key) {
   return r->host.setting ? r->host.setting(r->host.user,key) : NULL;
}
static void status(uber *r,const char *message) {
   if (r->host.status) r->host.status(r->host.user,message);
}
static void close_decoder(uber *r) {
   if (r->opus && r->opus_destroy) r->opus_destroy(r->opus);
   r->opus=NULL;
   if (r->opus_lib) dlclose(r->opus_lib);
   r->opus_lib=NULL;
   r->opus_create=NULL; r->opus_decode=NULL; r->opus_destroy=NULL;
}
static void fail(uber *r,const char *reason);
static void spectrum_view(uber *r);
static void registration_close(uber *r) {
   if (r->registration_job) {
      rr_http_async_dispose(r->registration_job);
      r->registration_job = NULL;
   }
}
static bool registration_start(uber *r) {
   if (r->registration_job || r->registered || r->registration_denied) return false;
   r->registration_length = 0;
   r->registration_reply[0] = 0;
   const char *proxy = setting(r, "proxy");
   rr_http_request_t req = {
      .url = r->registration_url, .method = "POST",
      .body = r->registration_body,
      .body_length = strlen(r->registration_body),
      .content_type = "application/json",
      .user_agent = "RustyRig/rrbridge-ubersdr",
      .proxy = proxy && *proxy ? proxy : NULL,
      .connect_timeout_ms = 5000, .timeout_ms = 10000,
      .max_body = sizeof(r->registration_reply)-1, .allow_http = true
   };
   r->registration_job = rr_http_async_start(&req);
   return r->registration_job != NULL;
}
static void registration_poll(uber *r) {
   if (!r->registration_job || !rr_http_async_ready(r->registration_job)) return;
   rr_http_response_t response = {0};
   bool received = false;
   if (!rr_http_async_take(r->registration_job, &response, &received)) return;
   r->registration_job = NULL;
   if (!received) {
      rr_http_response_clear(&response);
      r->registration_denied = true;
      fail(r, "UberSDR registration transport failure");
      return;
   }
   long status_code = response.status;
   if (response.body && response.length < sizeof(r->registration_reply)) {
      memcpy(r->registration_reply, response.body, response.length);
      r->registration_length = response.length;
      r->registration_reply[r->registration_length] = 0;
   }
   bool denied=rr_bridge_http_report(&r->host,"ubersdr",r->registration_url,status_code,
           r->registration_reply[0] ? r->registration_reply : "registration request rejected",true);
   rr_http_response_clear(&response);
   if (denied) {
      r->registration_denied=true;
      r->http_denied=true;
      r->terminal_reported=true;
      return;
   }
   dict *reply = json2dict(r->registration_reply);
   val_type_t allowed_type = reply ? dict_get_type(reply, "allowed") : VAL_END;
   bool accepted = reply &&
      ((allowed_type == VAL_BOOL && dict_get_bool(reply, "allowed", false)) ||
       !strcmp(dict_get(reply, "allowed", "false"), "true") ||
       dict_get_llong(reply, "allowed", 0) == 1);
   bool allowed = status_code == 200 && accepted;
   const char *reason = reply ? dict_get(reply, "reason", "") : "";
   char message[256];
   snprintf(message, sizeof(message), "UberSDR connection denied (%ld): %s",
            status_code, *reason ? reason : "registration failed");
   if (reply) dict_free(reply);
   if (allowed) {
      r->registered = true;
      status(r, "UberSDR session authorized; opening receive stream");
   } else {
      r->registration_denied = true;
      fail(r, message);
   }
}
static bool open_decoder(uber *r) {
   if (r->opus) return true;
   r->opus_lib=dlopen("libopus.so.0",RTLD_NOW|RTLD_LOCAL);
   if (!r->opus_lib) { status(r,"UberSDR requires libopus0 for audio decoding"); return false; }
   *(void **)(&r->opus_create)=dlsym(r->opus_lib,"opus_decoder_create");
   *(void **)(&r->opus_decode)=dlsym(r->opus_lib,"opus_decode");
   *(void **)(&r->opus_destroy)=dlsym(r->opus_lib,"opus_decoder_destroy");
   if (!r->opus_create || !r->opus_decode || !r->opus_destroy) { close_decoder(r); return false; }
   int err=-1;
   r->opus=r->opus_create((int)r->rate,(int)r->channels,&err);
   if (!r->opus || err) { close_decoder(r); return false; }
   return true;
}
static void fail(uber *r,const char *reason) {
   if (!r->failed) {
      status(r,reason);
      /* Private bridge IPC metadata: tell the directory UI why this
       * receiver is reconnecting, without touching the public catalog. */
      if (r->host.metadata) r->host.metadata(r->host.user,"connection.failure",reason);
   }
   r->failed=true;
   if (r->online && r->host.state) r->host.state(r->host.user,false,0,NULL);
   r->online=false;
   if (r->request && r->host.complete) r->host.complete(r->host.user,r->request,false);
   r->request=0;
}
/* UberSDR v4 Opus header is delta encoded:
 * flags, absolute timestamp/zigzag delta, optional rate+channels, quality, Opus. */
/* Host IPC audio packets have a fixed ceiling, unlike Opus decode buffers. */
static void uber_pcm_emit(uber *r,const int16_t *pcm,size_t frames) {
   if (!r->host.audio_pcm16) return;
   for (size_t off=0; off<frames; ) {
      size_t count=frames-off;
      if (count>RRP_BRIDGE_MEDIA_SAMPLES) count=RRP_BRIDGE_MEDIA_SAMPLES;
      r->host.audio_pcm16(r->host.user,pcm+off,count,r->rate);
      off+=count;
   }
}
/* UberSDR may deliver two-channel demodulated Opus. Bridge audio IPC is
 * mono, so fold stereo down safely; complex IQ/PCM uses its own framing
 * and must never be passed through this path. */
static void uber_pcm_emit_stereo(uber *r, const int16_t *interleaved, size_t frames) {
   int16_t mono[RRP_BRIDGE_MEDIA_SAMPLES];
   for (size_t off = 0; off < frames;) {
      size_t count = MIN(frames - off, (size_t)RRP_BRIDGE_MEDIA_SAMPLES);
      for (size_t i = 0; i < count; ++i) {
         int32_t left = interleaved[2 * (off + i)];
         int32_t right = interleaved[2 * (off + i) + 1];
         mono[i] = (int16_t)((left + right) / 2);
      }
      if (r->host.audio_pcm16) r->host.audio_pcm16(r->host.user, mono, count, r->rate);
      off += count;
   }
}
static bool opus_frame(uber *r,const uint8_t *data,size_t len) {
   if (len<3 || len>UBER_MAX_FRAME || data[0]>3) return false;
   unsigned flags=data[0];
   size_t off=1;
   if (flags&2) {
      if (len-off<8) return false;
      r->last_ts=le64(data+off);
      off+=8;
   } else {
      uint64_t delta=0;
      if (!r->metadata || !uvar(data,len,&off,&delta)) return false;
      /* Go's signed varint uses the low bit for sign. Timestamp unused by PCM. */
      int64_t signed_delta=(int64_t)(delta>>1) ^ -(int64_t)(delta&1);
      r->last_ts=(uint64_t)((int64_t)r->last_ts+signed_delta);
   }
   if (flags&2) {
      uint64_t rate=0;
      if (!uvar(data,len,&off,&rate) || off>=len || !valid_rate((unsigned)rate) || (data[off]!=1 && data[off]!=2)) return false;
      unsigned channels=data[off++];
      if (r->rate!=rate || r->channels!=channels) close_decoder(r);
      r->rate=(unsigned)rate;r->channels=channels;r->metadata=true;
   }
   if (flags&1) {
      if (len-off<4) return false;
      off+=4;
   }
   if (!r->metadata || off>=len || !open_decoder(r)) return false;
   int16_t pcm[5760*2];
   int frames=r->opus_decode(r->opus,data+off,(int)(len-off),pcm,5760,0);
   if (frames<=0 || frames>5760) return false;
   if (r->channels == 1) uber_pcm_emit(r, pcm, (size_t)frames);
   else if (r->channels == 2) uber_pcm_emit_stereo(r, pcm, (size_t)frames);
   else return false;
   r->last_audio=mono_us();
   r->audio_packets++;
   r->decoded_samples+=(uint64_t)frames;
   /* Report actual demodulated audio rather than treating WebSocket/session
    * registration alone as evidence of a playable receiver. */
   if (!r->last_report || r->last_audio-r->last_report>=UINT64_C(30000000)) {
      char message[240];
      snprintf(message,sizeof(message),
         "UberSDR Opus RX: %llu packets, %llu samples, rate=%u channels=%u, frequency=%" PRIu64 " mode=%s",
         (unsigned long long)r->audio_packets,
         (unsigned long long)r->decoded_samples,r->rate,r->channels,r->frequency,r->mode);
      status(r,message);
      r->last_report=r->last_audio;
   }
   if (!r->online) {
      r->online=true;r->failed=false;
      if (r->host.state) r->host.state(r->host.user,true,r->frequency,*r->mode?r->mode:"USB");
      status(r,"UberSDR online (native Opus receive audio)");
   }
   return true;
}
/* PCM4 carries native complex sample clocks. Feed the bounded bridge IQ
 * socket directly; 16 kHz is reserved for the independent AF demodulator. */
static bool uber_iq_frame(uber *r,const uint8_t *data,size_t len) {
   int16_t samples[UBER_PCM4_MAX_SAMPLES];
   size_t count = 0;
   if (!uber_pcm4_decode(&r->iq_decoder,data,len,samples,G_N_ELEMENTS(samples),&count))
      return false;
   if (!uber_iq_mode(r->mode)) {
      /* The remote may send a final IQ packet across a mode transition.
       * Decode it for predictor continuity without routing as audio. */
      return true;
   }
   for (size_t off = 0; off < count;) {
      size_t take = MIN(count - off, (size_t)RRP_BRIDGE_IQ_SAMPLES);
      if (r->host.iq)
         r->host.iq(r->host.user,samples + 2*off,take,
                    r->iq_decoder.rate,r->frequency,RRP_BRIDGE_IQ_CS16);
      off += take;
   }
   r->rate=r->iq_decoder.rate;
   r->channels=2;
   r->iq_packets++;
   r->iq_frames+=count;
   r->last_audio=mono_us();
   if (!r->online) {
      r->online=true;r->failed=false;
      if (r->host.state) r->host.state(r->host.user,true,r->frequency,r->mode);
      status(r,"UberSDR online (native lossless complex IQ)");
   }
   return true;
}
/* Isolate state updates from JSON/WebSocket transport: CAT confirmation
 * and rejection remain independently testable with no network runtime. */
static bool uber_observe_status(uber *r,uint64_t hz,const char *mode) {
   if (!r || !hz || !valid_mode(mode)) return false;
   bool changed=r->frequency!=hz || strcasecmp(r->mode,mode);
   r->frequency=hz;
   snprintf(r->mode,sizeof(r->mode),"%s",mode);
   for (char *c=r->mode;*c;c++) *c=(char)tolower((unsigned char)*c);
   if (changed && r->online && r->host.state)
      r->host.state(r->host.user,true,r->frequency,r->mode);
   if (r->request && r->wanted==r->frequency && !strcasecmp(r->wanted_mode,r->mode)) {
      char message[160];
      snprintf(message,sizeof(message),"UberSDR tune confirmed: %" PRIu64 " Hz %s",hz,r->mode);
      status(r,message);
      if (r->waterfall_enabled) r->waterfall_center=hz;
      if (r->host.complete) r->host.complete(r->host.user,r->request,true);
      r->request=0;
      return true;
   }
   return false;
}
static void uber_reject_request(uber *r,const char *why) {
   char message[320];
   snprintf(message,sizeof(message),"UberSDR server error: %s",why?why:"rejected operation");
   status(r,message);
   if (r->request) {
      if (r->host.complete) r->host.complete(r->host.user,r->request,false);
      r->request=0;
   }
}
static void ws_event(rr_transport_t *t,enum rr_transport_event event,
                     rr_transport_channel_t *channel,const uint8_t *data,size_t len,void *opaque) {
   (void)t;(void)channel;
   uber *r=opaque;
   if (event==RR_TRANSPORT_EVENT_BINARY_MESSAGE && data) {
      r->binary_packets++;
      if (len>=4 && !memcmp(data,"PCM4",4)) {
         if (!uber_iq_frame(r,data,len))
            fail(r,"UberSDR lossless IQ frame invalid or unsupported");
      } else if (!opus_frame(r,data,len)) {
         fail(r,"UberSDR Opus audio frame invalid or unsupported");
      }
   } else if (event==RR_TRANSPORT_EVENT_MESSAGE && data && len && len<=16384) {
      char *json=g_strndup((const char *)data,len);
      dict *d=json2dict(json);
      if (d) {
         const char *type=dict_get(d,"type","");
         if (!strcmp(type,"pong")) {
            r->pongs_seen++;
         } else if (!strcmp(type,"error")) {
            uber_reject_request(r,dict_get(d,"error","UberSDR rejected operation"));
         } else if (!strcmp(type,"status")) {
            int64_t hz=dict_get_llong(d,"frequency",0);
            const char *mode=dict_get(d,"mode",NULL);
            if (hz>0 && uber_observe_status(r,(uint64_t)hz,mode) &&
                r->spectrum_ws && r->waterfall_enabled)
               spectrum_view(r);
         }
         dict_free(d);
      }
      g_free(json);
   } else if ((event==RR_TRANSPORT_EVENT_CLOSE || event==RR_TRANSPORT_EVENT_ERROR) && !r->stopping) {
      if(event==RR_TRANSPORT_EVENT_ERROR) {
         char detail[200]={0};
         size_t n=data && len<sizeof(detail)?len:sizeof(detail)-1;
         if(data && n) memcpy(detail,data,n);
         if(rr_bridge_http_report(&r->host,"ubersdr",r->url,
            rr_bridge_http_status(detail),detail,true)) {
            r->http_denied=true;
            r->attempts=UBER_RETRIES;
            r->terminal_reported=true;
         }
      }
      r->ws_disconnects++;
      char message[200];
      snprintf(message,sizeof(message),
         "UberSDR WebSocket %s: decoded=%llu Opus packets; binary=%llu; reconnect=%u",
         event==RR_TRANSPORT_EVENT_ERROR?"error":"closed",
         (unsigned long long)r->audio_packets,(unsigned long long)r->binary_packets,r->attempts);
      fail(r,message);
   }
}

/* Spectrum is a completely independent receive-only WebSocket. Version 1
 * binary8 is intentionally used: it has compact full/delta rows and needs
 * neither an audio decoder nor a new DSP dependency. */
/* Discover the widest server-confirmed FFT span at zoom zero; never
 * stretch a narrow FFT over frequencies the provider did not measure. */
static double spectrum_bin_width(const uber *r,unsigned zoom) {
   double bw=r->max_bin_bandwidth>0?r->max_bin_bandwidth:UBER_SPEC_INITIAL_BIN_HZ;
   if (!zoom && r->probe_bin_bandwidth>bw) bw=r->probe_bin_bandwidth;
   while (zoom--) bw*=0.5;
   return MAX(UBER_SPEC_MIN_BIN_HZ,bw);
}
static uint64_t spectrum_center(const uber *r,double bw) {
   const double bins=r->spectrum_bins?r->spectrum_bins:1024.;
   const double span=MIN(UBER_SPEC_CEILING_HZ,bw*bins);
   double center=(double)(r->waterfall_center?r->waterfall_center:r->frequency);
   if (center<10000.) center=7100000.;
   center=MAX(span/2.,MIN(UBER_SPEC_CEILING_HZ-span/2.,center));
   return (uint64_t)(center+0.5);
}
static void spectrum_view(uber *r) {
   if (!r->spectrum_ws || rr_transport_state(r->spectrum_ws)!=RR_TRANSPORT_OPEN) return;
   const double bw=spectrum_bin_width(r,r->waterfall_zoom);
   const uint64_t center=spectrum_center(r,bw);
   r->requested_bin_bandwidth=bw;
   r->spectrum_configured=false;
   char message[160];
   int n=snprintf(message,sizeof(message),
      "{\"type\":\"zoom\",\"frequency\":%" PRIu64 ",\"binBandwidth\":%.4f}",center,bw);
   if (n>0 && (size_t)n<sizeof(message))
      (void)rr_transport_send_message(r->spectrum_ws,message,(size_t)n);
}
static void spectrum_reject_zoom(uber *r,const char *reason) {
   char message[256];
   snprintf(message,sizeof(message),"UberSDR waterfall refused spectrum zoom: %.175s",
            reason?reason:"unknown");
   status(r,message);
   if (!r->probe_bin_bandwidth) return;
   r->probe_bin_bandwidth=0;
   r->spectrum_probe_at=0;
   r->spectrum_probe_done=true;
   spectrum_view(r); /* Roll back to the last confirmed width. */
}
static void spectrum_probe_next(uber *r) {
   if (r->waterfall_zoom || r->spectrum_probe_done || !r->spectrum_bins ||
       !r->spectrum_ws || rr_transport_state(r->spectrum_ws)!=RR_TRANSPORT_OPEN) return;
   const double ceiling=MIN(100000.,UBER_SPEC_CEILING_HZ/r->spectrum_bins);
   const double next=MIN(ceiling,r->max_bin_bandwidth*2.);
   if (next<=r->max_bin_bandwidth*1.001) {
      r->spectrum_probe_done=true;
      r->probe_bin_bandwidth=0;
      return;
   }
   r->probe_bin_bandwidth=next;
   r->spectrum_probe_at=mono_us();
   spectrum_view(r);
}
static void spectrum_config(uber *r,const uint8_t *data,size_t len) {
   if (len<2 || data[0]!=0x1f || data[1]!=0x8b || len>16384) return;
   uint8_t decoded[8192]={0};
   z_stream z={0};
   z.next_in=(Bytef *)data;z.avail_in=(uInt)len;
   z.next_out=decoded;z.avail_out=sizeof(decoded)-1u;
   if (inflateInit2(&z,MAX_WBITS+16)!=Z_OK) return;
   int result=inflate(&z,Z_FINISH);
   inflateEnd(&z);
   if (result!=Z_STREAM_END || !z.total_out || z.total_out>=sizeof(decoded)) return;
   dict *d=json2dict((const char *)decoded);
   if (!d) return;
   const char *type=dict_get(d,"type","");
   if (!strcmp(type,"config")) {
      const char *bw=dict_get(d,"binBandwidth","");
      char *end=NULL;
      double parsed=strtod(bw,&end);
      if (end!=bw && end && !*end && parsed>=1.0 && parsed<=100000.0) {
         r->bin_bandwidth=parsed;
         r->spectrum_configured=true;
         if (r->probe_bin_bandwidth &&
             parsed < r->requested_bin_bandwidth*0.99) {
            if (parsed>r->max_bin_bandwidth) r->max_bin_bandwidth=parsed;
            r->probe_bin_bandwidth=0;
            r->spectrum_probe_at=0;
            r->spectrum_probe_done=true;
         }
      }
      /* The confirmed center belongs to the received row, not the
       * user's requested tuning focus. Keep that focus for zooming in
       * after a full-bandwidth overview. */
   } else if (!strcmp(type,"error")) {
      spectrum_reject_zoom(r,dict_get(d,"error","unknown"));
   }
   dict_free(d);
}
static bool spectrum_binary8(uber *r,const uint8_t *data,size_t len) {
   if (!r->waterfall_enabled || len<22 || len>UBER_MAX_FRAME ||
       memcmp(data,"SPEC",4) || data[4]!=1) return false;
   unsigned flags=data[5];
   const uint8_t *body=data+22;
   size_t length=len-22;
   if (flags==3) {
      if (length<128 || length>UBER_SPEC_MAX_BINS) return false;
      memcpy(r->spectrum_data,body,length);
      r->spectrum_bins=(unsigned)length;
   } else if (flags==4) {
      if (!r->spectrum_bins || length<2) return false;
      unsigned changes=(unsigned)body[0]|((unsigned)body[1]<<8);
      if (changes>r->spectrum_bins || length!=2u+3u*changes) return false;
      for (unsigned i=0;i<changes;i++) {
         unsigned bin=(unsigned)body[2+i*3]|((unsigned)body[3+i*3]<<8);
         if (bin>=r->spectrum_bins) return false;
      }
      for (unsigned i=0;i<changes;i++) {
         unsigned bin=(unsigned)body[2+i*3]|((unsigned)body[3+i*3]<<8);
         r->spectrum_data[bin]=body[4+i*3];
      }
   } else return false;
   /* Only complete rows confirm a changed FFT width. */
   if (flags==3) {
      r->spectrum_probe_at=0;
      if (!r->spectrum_configured && r->requested_bin_bandwidth>=1.0)
         r->bin_bandwidth=r->requested_bin_bandwidth;
      if (r->bin_bandwidth>=1.0 && r->waterfall_zoom==0) {
         if (r->bin_bandwidth>r->max_bin_bandwidth)
            r->max_bin_bandwidth=r->bin_bandwidth;
         spectrum_probe_next(r);
      }
   }
   uint64_t now=mono_us();
   if (r->waterfall_sent_at && now>=r->waterfall_sent_at &&
       now-r->waterfall_sent_at<UINT64_C(100000)) return true;
   uint64_t center=le64(data+14);
   double span=r->bin_bandwidth*(double)r->spectrum_bins;
   if (center<10000 || center>60000000 || span<128.0 || span>60000000.0) return false;
   uint64_t half=(uint64_t)(span/2.0);
   rr_bridge_spectrum_row row={.magic=RR_BRIDGE_SPECTRUM_MAGIC,
                               .version=1,.bins=RR_BRIDGE_SPECTRUM_BINS,
                               .sequence=(uint32_t)++r->waterfall_rows,
                               .low_hz=center>half?center-half:1,
                               .high_hz=center+(uint64_t)(span/2.0)};
   if (row.high_hz<=row.low_hz || row.high_hz>UINT64_C(10000000000)) return false;
   for (unsigned i=0;i<RR_BRIDGE_SPECTRUM_BINS;i++) {
      unsigned k=(unsigned)((uint64_t)i*r->spectrum_bins/RR_BRIDGE_SPECTRUM_BINS);
      row.power[i]=r->spectrum_data[(k+r->spectrum_bins/2u)%r->spectrum_bins];
   }
   (void)rr_bridge_spectrum_send(RR_BRIDGE_SPECTRUM_FD,&row);
   r->waterfall_sent_at=now;
   if (!r->waterfall_ready) {
      r->waterfall_ready=true;
      status(r,"UberSDR RF waterfall receiving native spectrum rows");
   }
   return true;
}
static void spectrum_event(rr_transport_t *transport,enum rr_transport_event event,
                           rr_transport_channel_t *channel,const uint8_t *data,size_t len,void *user) {
   (void)transport;(void)channel;
   uber *r=user;
   if (event==RR_TRANSPORT_EVENT_OPEN) {
      r->spectrum_bins=0;
      spectrum_view(r);
   } else if (event==RR_TRANSPORT_EVENT_BINARY_MESSAGE && data) {
      if (len>=4 && !memcmp(data,"SPEC",4))
         (void)spectrum_binary8(r,data,len);
      else spectrum_config(r,data,len);
   } else if (event==RR_TRANSPORT_EVENT_MESSAGE && data && len<4096) {
      /* Some releases send JSON control text rather than gzip. */
      char *json=g_strndup((const char *)data,len);
      dict *d=json2dict(json);
      if (d && !strcmp(dict_get(d,"type",""),"error")) {
         spectrum_reject_zoom(r,dict_get(d,"error","unknown"));
      }
      if (d) dict_free(d);
      g_free(json);
   } else if ((event==RR_TRANSPORT_EVENT_CLOSE || event==RR_TRANSPORT_EVENT_ERROR) && !r->stopping) {
      if(event==RR_TRANSPORT_EVENT_ERROR) {
         char detail[200]={0};
         size_t n=data && len<sizeof(detail)?len:sizeof(detail)-1;
         if(data && n) memcpy(detail,data,n);
         if(rr_bridge_http_report(&r->host,"ubersdr",r->spectrum_url,
            rr_bridge_http_status(detail),detail,false)) {
            r->spectrum_denied=true;
            r->waterfall_attempts=UBER_SPEC_RETRIES;
         }
      }
      r->waterfall_ready=false;
      r->spectrum_bins=0;
      if (r->waterfall_enabled) {
         char message[256];
         snprintf(message,sizeof(message),
            "UberSDR RF waterfall WebSocket %s (attempt %u/%u)%s; RX audio unaffected",
            event==RR_TRANSPORT_EVENT_ERROR ? "transport error" : "disconnected",
            r->waterfall_attempts,UBER_SPEC_RETRIES,
            r->spectrum_denied ? "; retry denied" : "");
         status(r,message);
         if (r->waterfall_attempts>=UBER_SPEC_RETRIES)
            status(r,"UberSDR RF waterfall unavailable; RX audio continues normally");
      }
   }
}
static bool set_waterfall(void *instance,bool enabled,unsigned zoom,uint64_t center_hz) {
   uber *r=instance;
   if (!r || zoom>12 || center_hz>60000000) return false;
   r->waterfall_enabled=enabled;
   if (r->waterfall_zoom!=zoom) {
      r->probe_bin_bandwidth=0;
      r->spectrum_probe_at=0;
   }
   r->waterfall_zoom=zoom;
   r->waterfall_center=center_hz ? center_hz : r->frequency;
   r->waterfall_sent_at=0;
   if (!enabled) {
      if (r->spectrum_ws) rr_transport_close(r->spectrum_ws);
      r->waterfall_ready=false;
      r->spectrum_bins=0;
      return true;
   }
   r->waterfall_attempts=0;
   r->waterfall_retry=0;
   spectrum_view(r);
   return true;
}

static void *create(const rrp_sdr_host_t *host) {
   uber *r=host ? calloc(1,sizeof(*r)) : NULL;
   if (r) r->host=*host;
   return r;
}
static void destroy(void *instance) {
   uber *r=instance;
   if (!r) return;
   r->stopping=true;
   if (r->spectrum_ws) {
      rr_transport_close(r->spectrum_ws);
      rr_transport_poll(r->spectrum_ws,0);
      if (rr_transport_state(r->spectrum_ws)==RR_TRANSPORT_CLOSED) rr_transport_wss_release(r->spectrum_ws);
   }
   if (r->ws) {
      rr_transport_close(r->ws);
      rr_transport_poll(r->ws,0);
      if (rr_transport_state(r->ws)==RR_TRANSPORT_CLOSED) rr_transport_wss_release(r->ws);
   }
   registration_close(r);
   close_decoder(r);
   free(r);
}
static bool capabilities(void *instance,rrp_sdr_capabilities_t *out) {
   if (!instance || !out) return false;
   *out=(rrp_sdr_capabilities_t){.rx=true,.rx_audio=true,.rx_waterfall=true,
      .waterfall_zoom=true,.waterfall_zoom_min=0,.waterfall_zoom_max=12,
      .rx_iq=true,.rx_min_hz=10000,.rx_max_hz=60000000,
      .rx_modes="USB LSB AM SAM FM NFM CW CWN CWU CWL IQ IQ48 IQ96 IQ192 IQ384"};
   return true;
}
static bool start(void *instance) {
   uber *r=instance;
   if (!r) return false;
   const char *host=setting(r,"host"),*port=setting(r,"port"),*secure=setting(r,"secure");
   const char *frequency=setting(r,"frequency"),*mode=setting(r,"mode");
   if (!host || !*host || strlen(host)>253 ||
       strspn(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")!=strlen(host)) return false;
   char *end=NULL;
   unsigned long p=port && *port ? strtoul(port,&end,10) : 0;
   if (port && *port && (end==port || *end || !p || p>65535)) return false;
   bool tls=secure && (!strcmp(secure,"1") || !strcasecmp(secure,"true"));
   if (!p) p=tls?443:80;
   if (frequency && *frequency) {
      r->frequency=strtoull(frequency,&end,10);
      if (end==frequency || *end || r->frequency<10000 || r->frequency>60000000) return false;
   } else r->frequency=7100000;
   snprintf(r->mode,sizeof(r->mode),"%s",valid_mode(mode)?mode:"USB");
   for (char *c=r->mode; *c; ++c) *c=(char)g_ascii_tolower(*c);
   if (!strcmp(r->mode,"cw")) snprintf(r->mode,sizeof(r->mode),"cwu");
   else if (!strcmp(r->mode,"cwn")) snprintf(r->mode,sizeof(r->mode),"cwl");
   char *session=g_uuid_string_random();
   char *encoded=g_uri_escape_string(session,NULL,FALSE);
   int reg=snprintf(r->registration_url,sizeof(r->registration_url),"%s://%s:%lu/connection",tls?"https":"http",host,p);
   int body=snprintf(r->registration_body,sizeof(r->registration_body),"{\"user_session_id\":\"%s\"}",encoded);
   int lo=0,hi=0;
   uber_passband(r->mode,&lo,&hi);
   int n=snprintf(r->url,sizeof(r->url),
      "%s://%s:%lu/ws?frequency=%" PRIu64 "&mode=%s&format=opus&version=4&user_session_id=%s&bandwidthLow=%d&bandwidthHigh=%d",
      tls?"wss":"ws",host,p,r->frequency,r->mode,encoded,lo,hi);
   int sn=snprintf(r->spectrum_url,sizeof(r->spectrum_url),
      "%s://%s:%lu/ws/user-spectrum?user_session_id=%s&mode=binary8&version=1&frequency=%" PRIu64 "&bin_bandwidth=%.1f",
      tls?"wss":"ws",host,p,encoded,r->frequency,2500.0);
   g_free(encoded);g_free(session);
   if (sn<0 || (size_t)sn>=sizeof(r->spectrum_url) || n<0 || (size_t)n>=sizeof(r->url) || reg<0 || (size_t)reg>=sizeof(r->registration_url) || body<0 || (size_t)body>=sizeof(r->registration_body)) return false;
   r->bin_bandwidth=UBER_SPEC_INITIAL_BIN_HZ;
   r->max_bin_bandwidth=UBER_SPEC_INITIAL_BIN_HZ;
   r->started=true;
   return true;
}
/* Receive callbacks can update last_audio after a poll snapshot was taken.
 * Do not subtract a newer monotonic timestamp from an older one. */
static bool uber_audio_stalled(const uber *r,uint64_t now) {
   return r->online && r->last_audio && now>=r->last_audio &&
      now-r->last_audio>UINT64_C(15000000);
}
static void poll_receiver(void *instance) {
   uber *r=instance;
   if (!r || !r->started || r->stopping) return;
   uint64_t now=mono_us();
   if (!r->registered && !r->registration_denied && !r->http_denied && !r->registration_job && now>=r->retry) {
      if (!registration_start(r)) { fail(r,"Unable to start UberSDR session registration"); r->registration_denied=true; }
   }
   registration_poll(r);
   if (r->registration_denied) {
      if (!r->terminal_reported) {
         r->terminal_reported=true;
         if (r->host.metadata)
            r->host.metadata(r->host.user,"connection.terminal",
                             "UberSDR session registration denied or failed");
      }
      return;
   }
   if (!r->registered) return;
   /* Waterfall never participates in audio connection health or retry
    * accounting. A spectrum rejection cannot disconnect demodulated RX. */
   if (r->spectrum_ws) {
      rr_transport_poll(r->spectrum_ws,0);
      if (r->probe_bin_bandwidth && r->spectrum_probe_at &&
          now>=r->spectrum_probe_at &&
          now-r->spectrum_probe_at>UINT64_C(3000000)) {
         /* Some versions silently stop sending full rows on unsupported
          * wide requests. Restore the last verified FFT instead of
          * leaving a blank waterfall; RX audio remains unaffected. */
         spectrum_reject_zoom(r,"wideband probe timed out");
      }
      if (rr_transport_state(r->spectrum_ws)==RR_TRANSPORT_CLOSED) {
         rr_transport_wss_release(r->spectrum_ws);
         r->spectrum_ws=NULL;
         r->waterfall_ready=false;
         r->spectrum_bins=0;
         r->waterfall_retry=now+UINT64_C(3000000)*(UINT64_C(1)<<(r->waterfall_attempts ? r->waterfall_attempts-1 : 0));
      }
   }
   if (r->waterfall_enabled && !r->spectrum_denied && !r->spectrum_ws &&
       r->waterfall_attempts<UBER_SPEC_RETRIES && now>=r->waterfall_retry && r->online) {
      r->waterfall_attempts++;
      const char *proxy=setting(r,"proxy");
      rr_wss_client_options_proxy_t opts={.secure={.user_agent="RustyRig/rrbridge-ubersdr"},.proxy_url=proxy};
      r->spectrum_ws=proxy && *proxy ?
         rr_transport_wss_connect_proxy(r->spectrum_url,&opts,spectrum_event,r) :
         rr_transport_wss_connect(r->spectrum_url,(const rr_wss_client_options_t *)&opts,spectrum_event,r);
      if (!r->spectrum_ws) {
         char message[192];
         snprintf(message,sizeof(message),
            "UberSDR RF waterfall WebSocket connect failed (attempt %u/%u); RX audio unaffected",
            r->waterfall_attempts,UBER_SPEC_RETRIES);
         status(r,message);
         r->waterfall_retry=now+UINT64_C(3000000)*(UINT64_C(1)<<(r->waterfall_attempts-1));
      }
   }
   /* After five failed WebSocket/audio sessions, return this receiver to
    * the directory as UNREACHABLE rather than occupying a yellow slot. */
   if (!r->ws && r->attempts>=UBER_RETRIES && !r->terminal_reported) {
      r->terminal_reported=true;
      fail(r,"UberSDR retries exhausted (5 attempts)");
      if (r->host.metadata)
         r->host.metadata(r->host.user,"connection.terminal",
                          "UberSDR audio or connection failed after 5 attempts");
      return;
   }
   if (!r->ws && !r->http_denied && r->attempts<UBER_RETRIES && now>=r->retry) {
      close_decoder(r);r->metadata=false;r->rate=0;r->channels=0;
      memset(&r->iq_decoder,0,sizeof(r->iq_decoder));
      r->attempts++;
      r->failed=false;r->online=false;r->last_audio=0;
      char message[160];
      snprintf(message,sizeof(message),"UberSDR opening RX WebSocket (attempt %u, max backoff %us)",
          r->attempts, 3u << (UBER_RETRIES-1));
      status(r,message);
      r->connection_started=now; r->last_report=0; r->last_ping=0;
      const char *proxy=setting(r,"proxy");
      rr_wss_client_options_proxy_t options={.secure={.user_agent="RustyRig/rrbridge-ubersdr"},.proxy_url=proxy};
      r->ws=proxy && *proxy ?
         rr_transport_wss_connect_proxy(r->url,&options,ws_event,r) :
         rr_transport_wss_connect(r->url,(const rr_wss_client_options_t *)&options,ws_event,r);
      r->deadline=now+UINT64_C(15000000);
      if (!r->ws) r->retry=now+UINT64_C(3000000)*(UINT64_C(1)<<(r->attempts ? r->attempts-1 : 0));
   }
   if (r->ws) {
      rr_transport_poll(r->ws,0);
      if (rr_transport_state(r->ws)==RR_TRANSPORT_CLOSED) {
         rr_transport_wss_release(r->ws);r->ws=NULL;
         r->retry=now+UINT64_C(3000000)*(UINT64_C(1)<<(r->attempts ? r->attempts-1 : 0));
      }
   }
   /* Refresh after callbacks: they can receive PCM and update last_audio. */
   now=mono_us();
   /* UberSDR's supported client sends JSON application keepalives. Keep
    * them on this nonblocking receiver poll, without a separate thread. */
   if (r->ws && rr_transport_state(r->ws)==RR_TRANSPORT_OPEN &&
       (!r->last_ping || (now>=r->last_ping && now-r->last_ping >= UINT64_C(10000000)))) {
      static const char ping[]="{\"type\":\"ping\"}";
      if (rr_transport_send_message(r->ws,ping,sizeof(ping)-1)==RR_TRANSPORT_OK) {
         r->pings_sent++;
         r->last_ping=now;
      } else {
         /* Retry later or let the normal WebSocket close handler reconnect. */
         r->last_ping=now;
      }
   }
   if (r->ws && !r->online && now>r->deadline) {
      char message[224];
      snprintf(message,sizeof(message),
          "UberSDR no decodable RX audio/IQ within 15s: websocket=%d binary=%llu opus=%llu attempt=%u/%u",
          (int)rr_transport_state(r->ws),(unsigned long long)r->binary_packets,
          (unsigned long long)r->audio_packets,r->attempts,UBER_RETRIES);
      fail(r,message);
      rr_transport_close(r->ws);
   }
   if (r->online && r->last_audio && now>=r->last_audio &&
       now-r->last_audio<UINT64_C(15000000) && now>=r->connection_started &&
       now-r->connection_started>UINT64_C(60000000)) {
      r->attempts=0; /* Healthy minute of audio: subsequent drop starts at short retry. */
   }
   if (uber_audio_stalled(r,now)) {
      char message[248];
      snprintf(message,sizeof(message),
          "UberSDR RX stalled: silent=%llums Opus=%llu samples=%llu binary=%llu ping/pong=%u/%u socket=%d; reconnecting",
          (unsigned long long)((now-r->last_audio)/1000),
          (unsigned long long)r->audio_packets,
          (unsigned long long)r->decoded_samples,
          (unsigned long long)r->binary_packets,r->pings_sent,r->pongs_seen,
          (int)rr_transport_state(r->ws));
      fail(r,message);
      if (r->ws) rr_transport_close(r->ws);
   }
   if (r->request && now>r->deadline) {
      char message[200];
      snprintf(message,sizeof(message),"UberSDR tune timed out waiting for status: requested=%" PRIu64 " Hz %s; observed=%" PRIu64 " Hz %s",
          r->wanted,r->wanted_mode,r->frequency,r->mode);
      status(r,message);
      if (r->host.complete) r->host.complete(r->host.user,r->request,false);
      r->request=0;
   }
}
static bool tune_command(void *instance,uint64_t hz,const char *mode,char *command,size_t size) {
   if (!instance || !command || !size || !valid_mode(mode) || hz<10000 || hz>60000000) return false;
   int n=snprintf(command,size,"UberSDR tune %" PRIu64 " %s",hz,mode);
   return n>0 && (size_t)n<size;
}
static bool set_receiver(void *instance,uint64_t request,uint64_t hz,const char *mode) {
   uber *r=instance;
   if (!r || !r->online || r->request || !request || !valid_mode(mode) ||
       hz<10000 || hz>60000000 || !r->ws) return false;
   /* A no-op retune does not elicit a new status frame upstream. */
   const char *wire_mode=!strcasecmp(mode,"CW") ? "cwu" : !strcasecmp(mode,"CWN") ? "cwl" : mode;
   if (hz==r->frequency && !strcasecmp(wire_mode,r->mode)) {
      if (r->host.complete) r->host.complete(r->host.user,request,true);
      return true;
   }
   char message[240];
   int lo=0,hi=0;
   uber_passband(mode,&lo,&hi);
   char lowercase[16]; snprintf(lowercase,sizeof(lowercase),"%s",wire_mode);
   for (char *c=lowercase; *c; ++c) *c=(char)g_ascii_tolower(*c);
   int n=snprintf(message,sizeof(message),
      "{\"type\":\"tune\",\"frequency\":%" PRIu64 ",\"mode\":\"%s\",\"bandwidthLow\":%d,\"bandwidthHigh\":%d}",hz,lowercase,lo,hi);
   if (n<0 || (size_t)n>=sizeof(message) ||
       rr_transport_send_message(r->ws,message,(size_t)n)!=RR_TRANSPORT_OK) {
      status(r,"UberSDR tune could not be queued to upstream WebSocket");
      return false;
   }
   r->wanted=hz;
   snprintf(r->wanted_mode,sizeof(r->wanted_mode),"%s",lowercase);
   r->request=request;r->deadline=mono_us()+UINT64_C(8000000);
   char notice[160];
   snprintf(notice,sizeof(notice),"UberSDR tune sent: %" PRIu64 " Hz %s; waiting for receiver status",hz,lowercase);
   status(r,notice);
   return true;
}
static const rrp_sdr_driver_t driver={
   .abi_version=RRP_SDR_ABI_VERSION,.name="ubersdr",.create=create,.destroy=destroy,
   .capabilities=capabilities,.start=start,.poll=poll_receiver,
   .set_receiver=set_receiver,.tune=tune_command,.set_waterfall=set_waterfall
};
rr_module_event_t modexports[]={{0}};
bool rr_module_init(void) {return rrp_sdr_register(&driver);}
void rr_module_shutdown(void) {rrp_sdr_unregister(&driver);}
