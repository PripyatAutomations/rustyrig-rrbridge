# KiwiSDR sound/control and waterfall use RustyAxe's native OpenSSL/wslay
# rr_transport client. No Mongoose transport exists in this bridge.
ifneq ($(OS),DARWIN)
ifeq (${PLATFORM},posix)
rrbridge_modules := bin/rrbridge-kiwi$(BRIDGE_MODULE_SUFFIX) bin/rrbridge-openwebrx$(BRIDGE_MODULE_SUFFIX) bin/rrbridge-websdr$(BRIDGE_MODULE_SUFFIX) $(if $(filter WIN64,$(OS)),,bin/rrbridge-rtl_tcp$(BRIDGE_MODULE_SUFFIX)) bin/rrbridge-spyserver$(BRIDGE_MODULE_SUFFIX) $(if $(filter WIN64,$(OS)),,bin/rrbridge-fmdx$(BRIDGE_MODULE_SUFFIX)) bin/rrbridge-novasdr$(BRIDGE_MODULE_SUFFIX) bin/rrbridge-ubersdr$(BRIDGE_MODULE_SUFFIX)
bins += ${rrbridge_modules}
extra_clean += ${BUILD_DIR}/rrbridge/module.kiwi.o ${rrbridge_modules}
${BUILD_DIR}/rrbridge/module.kiwi.o: rrbridge/module.kiwi.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -DRRBRIDGE_VERSION=\"$(VERSION)\" -fPIC -c -o $@ $<
bin/rrbridge-kiwi$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.kiwi.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
# OpenWebRX(+) uses the same native OpenSSL/wslay transport and bridge IPC.
extra_clean += ${BUILD_DIR}/rrbridge/module.openwebrx.o
${BUILD_DIR}/rrbridge/module.openwebrx.o: rrbridge/module.openwebrx.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-openwebrx$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.openwebrx.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
# Classic WebSDR is restricted to explicitly operator-authorized endpoints.
# The experimental parser has no runtime Python/Node/WebKit dependency.
extra_clean += ${BUILD_DIR}/rrbridge/module.websdr.o
${BUILD_DIR}/rrbridge/module.websdr.o: rrbridge/module.websdr.c rrbridge/websdr.codec.h ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-websdr$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.websdr.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}

# Network-only rtl_tcp exposes typed CU8 IQ; DSP stays in shared host graph.
extra_clean += ${BUILD_DIR}/rrbridge/module.rtl_tcp.o
${BUILD_DIR}/rrbridge/module.rtl_tcp.o: rrbridge/module.rtl_tcp.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-rtl_tcp$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.rtl_tcp.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
# FM-DX MP3 WebSocket transport with optional read-only RF scan snapshots.
# ffmpeg stays optional; RustyAxe HTTP jobs keep Spectrum Graph reads off the media loop.
extra_clean += ${BUILD_DIR}/rrbridge/module.fmdx.o
${BUILD_DIR}/rrbridge/module.fmdx.o: rrbridge/module.fmdx.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-fmdx$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.fmdx.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
# NovaSDR native Opus/ADPCM WebSocket receive bridge. Opus loads at runtime.
extra_clean += ${BUILD_DIR}/rrbridge/module.novasdr.o
${BUILD_DIR}/rrbridge/module.novasdr.o: rrbridge/module.novasdr.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-novasdr$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.novasdr.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe -lm $(BRIDGE_DLOPEN_LIB) ${MEDIA_LDFLAGS}
# UberSDR protocol v4 receive-only Opus bridge.
extra_clean += ${BUILD_DIR}/rrbridge/module.ubersdr.o
${BUILD_DIR}/rrbridge/module.ubersdr.o: rrbridge/module.ubersdr.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-ubersdr$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.ubersdr.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe $(BRIDGE_DLOPEN_LIB) -lz ${MEDIA_LDFLAGS}
# Native SpyServer v2 complex IQ and on-demand RF waterfall.
extra_clean += ${BUILD_DIR}/rrbridge/module.spyserver.o
${BUILD_DIR}/rrbridge/module.spyserver.o: rrbridge/module.spyserver.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -fPIC -c -o $@ $<
bin/rrbridge-spyserver$(BRIDGE_MODULE_SUFFIX): ${BUILD_DIR}/rrbridge/module.spyserver.o ${librrprotocol} ${librustyaxe}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} ${LIB_LDFLAGS} -o $@ $< -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
endif
endif

.PHONY: test-rrbridge-startup
test-rrbridge-startup: bin/rrbridge bin/rrbridge-kiwi$(BRIDGE_MODULE_SUFFIX)
	@bash rrbridge/tests/test_module_discovery.sh

.PHONY: test-rrbridge-kiwi
test-rrbridge-kiwi:
	@mkdir -p ${BUILD_DIR}/rrbridge
	@echo "[link] $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -Wno-unknown-warning-option -Wall -Wextra $(RR_WARNING_FLAGS) -I. -DRRBRIDGE_VERSION=\"$(VERSION)\" -o ${BUILD_DIR}/rrbridge/test.kiwi rrbridge/module.kiwi.c rrbridge/tests/kiwi.c -L. -Wl,-rpath,"${CURDIR}" -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
	@${BUILD_DIR}/rrbridge/test.kiwi

# Bounded Kiwi I/Q framing is a pure-C test with no SDR or GTK.
.PHONY: test-rrbridge-kiwi-iq
test-rrbridge-kiwi-iq:
	@mkdir -p ${BUILD_DIR}/rrbridge
	$(Q)${CC} ${CFLAGS} -I. -o ${BUILD_DIR}/rrbridge/test.kiwi_iq rrbridge/tests/kiwi_iq.c
	@${BUILD_DIR}/rrbridge/test.kiwi_iq

.PHONY: test-rrbridge-ubersdr-pcm4
test-rrbridge-ubersdr-pcm4:
	@mkdir -p ${BUILD_DIR}/rrbridge
	$(Q)${CC} ${CFLAGS} -I. -o ${BUILD_DIR}/rrbridge/test.ubersdr_pcm4 rrbridge/tests/ubersdr_pcm4.c
	@${BUILD_DIR}/rrbridge/test.ubersdr_pcm4

.PHONY: test-rrbridge-ubersdr-audio
test-rrbridge-ubersdr-audio:
	@mkdir -p ${BUILD_DIR}/rrbridge
	$(Q)${CC} ${MEDIA_CFLAGS} -Wno-unknown-warning-option -Wall -Wextra $(RR_WARNING_FLAGS) -I. -o ${BUILD_DIR}/rrbridge/test.ubersdr rrbridge/tests/ubersdr_audio.c -L. -Wl,-rpath,"${CURDIR}" -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS} ${BRIDGE_DLOPEN_LIB} -lz
	@${BUILD_DIR}/rrbridge/test.ubersdr

.PHONY: test-rrbridge-openwebrx
test-rrbridge-openwebrx:
	@mkdir -p ${BUILD_DIR}/rrbridge
	@echo "[link] $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -Wno-unknown-warning-option -Wall -Wextra $(RR_WARNING_FLAGS) -I. -o ${BUILD_DIR}/rrbridge/test.openwebrx rrbridge/module.openwebrx.c rrbridge/tests/openwebrx.c -L. -Wl,-rpath,"${CURDIR}" -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
	@${BUILD_DIR}/rrbridge/test.openwebrx

# Entire WebSDR codec regression test is pure C, no network or Python.
.PHONY: test-rrbridge-websdr
test-rrbridge-websdr:
	@mkdir -p ${BUILD_DIR}/rrbridge
	$(Q)${CC} ${CFLAGS} -I. -o ${BUILD_DIR}/rrbridge/test.websdr rrbridge/tests/websdr_audio.c
	@${BUILD_DIR}/rrbridge/test.websdr

# Native FM-DX decoder and stereo frame-boundary tests (no live receiver).
.PHONY: test-rrbridge-fmdx
test-rrbridge-fmdx:
	@mkdir -p ${BUILD_DIR}/rrbridge
	$(Q)${CC} ${MEDIA_CFLAGS} -I.  -o ${BUILD_DIR}/rrbridge/test.fmdx rrbridge/tests/fmdx_audio.c ${MEDIA_LDFLAGS} 
	@${BUILD_DIR}/rrbridge/test.fmdx

# Real MP3 decode, separate L/R tones, native 48 kHz stereo, no network.
.PHONY: test-rrbridge-fmdx-mp3
test-rrbridge-fmdx-mp3:
	@if command -v ffmpeg >/dev/null 2>&1; then \
		mkdir -p ${BUILD_DIR}/rrbridge; \
		ffmpeg -nostdin -hide_banner -loglevel error -y \
			-f lavfi -i 'sine=frequency=1000:sample_rate=48000:duration=3' \
			-f lavfi -i 'sine=frequency=3000:sample_rate=48000:duration=3' \
			-filter_complex '[0:a][1:a]amerge=inputs=2' -ac 2 -ar 48000 \
			-c:a libmp3lame -b:a 192k ${BUILD_DIR}/rrbridge/test.fmdx.mp3 || exit 1; \
		${CC} ${MEDIA_CFLAGS} -I.  \
			-o ${BUILD_DIR}/rrbridge/test.fmdx_mp3 rrbridge/tests/fmdx_mp3.c \
			${MEDIA_LDFLAGS}  || exit 1; \
		${BUILD_DIR}/rrbridge/test.fmdx_mp3 ${BUILD_DIR}/rrbridge/test.fmdx.mp3; \
	else echo 'SKIP: ffmpeg is needed for FM-DX MP3 decode integration'; fi

# Real-tone IQ decoding and speaker-mixer integration, no SDR hardware needed.
.PHONY: test-rrbridge-iq-audio
test-rrbridge-iq-audio: ${librrprotocol}
	@mkdir -p ${BUILD_DIR}/rrbridge
	@echo "[link] $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -Wall -Wextra -I. -o ${BUILD_DIR}/rrbridge/test.iq_audio rrbridge/tests/iq_audio.c -L. -Wl,-rpath,"${CURDIR}" -lrrprotocol -lm ${MEDIA_LDFLAGS}
	@${BUILD_DIR}/rrbridge/test.iq_audio
	@echo "[link] $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -Wall -Wextra -I. -o ${BUILD_DIR}/rrbridge/test.iq_speaker rrbridge/tests/iq_speaker.c -L. -Wl,-rpath,"${CURDIR}" -lrrprotocol $(shell pkg-config --cflags --libs librustyrig glib-2.0) -lm ${MEDIA_LDFLAGS}
	@${BUILD_DIR}/rrbridge/test.iq_speaker

# Bridge host uses the same named-section parser as rrserver (one source of truth).
ifneq ($(OS),DARWIN)
ifeq (${PLATFORM},posix)
rrbridge_host_objs := ${BUILD_DIR}/rrbridge/main.o
bins += $(BRIDGE_HOST)
extra_clean += ${rrbridge_host_objs} $(BRIDGE_HOST)
${BUILD_DIR}/rrbridge/main.o: rrbridge/main.c ${BUILD_HEADERS} ${OBJECT_ORDER_ONLY}
	@mkdir -p $(dir $@)
	@echo "[compile] $< => $@"
	$(Q)${CC} ${MEDIA_CFLAGS} -c -o $@ $<
$(BRIDGE_HOST): ${rrbridge_host_objs} ${librustyaxe} ${librrprotocol} ${librrsdrutils}
	@mkdir -p bin
	@echo "[link] $@"
	$(Q)${CC} -o $@ ${rrbridge_host_objs} -lrrprotocol -lrustyaxe ${MEDIA_LDFLAGS}
endif
endif

.PHONY: check-rrbridge-native
check-rrbridge-native:
	@! grep -En 'mongoose\.h|\bmg_[[:alnum:]_]+\b|\bMG_EV_' rrbridge/main.c rrbridge/module.kiwi.c rrbridge/module.openwebrx.c rrbridge/module.websdr.c rrbridge/module.rtl_tcp.c rrbridge/module.spyserver.c rrbridge/module.fmdx.c || { echo 'Unexpected Mongoose dependency in rrbridge' >&2; exit 1; }

