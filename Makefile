# Independent RustyRig SDR transport bridge.
.DEFAULT_GOAL := all
PREFIX ?= /usr
LIBEXECDIR ?= $(PREFIX)/libexec/rustyrig
MODULEDIR ?= $(PREFIX)/lib/rustyrig/modules
BUILD_DIR ?= build
CC ?= cc
VERSION ?= 1.2.1-pre
Q := $(if $(filter 1,$(V)),,@)
OS := $(if $(filter UCRT64,$(MSYSTEM)),WIN64,$(shell uname -s))
PLATFORM := posix
BRIDGE_MODULE_SUFFIX := $(if $(filter WIN64,$(OS)),.dll,.so)
BRIDGE_HOST := $(if $(filter WIN64,$(OS)),bin/rrbridge.exe,bin/rrbridge)
BRIDGE_DLOPEN_LIB := $(if $(filter WIN64,$(OS)),,-ldl)
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -Wall -Wextra -std=gnu2x -D_GNU_SOURCE
CPPFLAGS += -I$(BUILD_DIR) -idirafter . $(shell $(PKG_CONFIG) --cflags librustyaxe librrprotocol glib-2.0 rustyrig-worker)
MEDIA_CFLAGS = $(CPPFLAGS) $(CFLAGS)
MEDIA_LDFLAGS = $(LDFLAGS) $(shell $(PKG_CONFIG) --libs librrprotocol librustyaxe glib-2.0) -lm $(if $(filter WIN64,$(OS)),-lws2_32)
LIB_LDFLAGS = -shared
ifeq ($(OS),WIN64)
LIB_LDFLAGS += -Wl,--export-all-symbols
endif
USE_RTLSDR ?= $(shell $(PKG_CONFIG) --exists librtlsdr && echo true || echo false)
RR_WARNING_FLAGS ?=
BUILD_HEADERS := $(BUILD_DIR)/build_config.h
OBJECT_ORDER_ONLY :=
# Shared RustyRig/transport libraries come from the installed development SDK.
librrprotocol :=
librustyaxe :=
librrsdrutils :=
extra_clean :=
bins :=

include rrbridge/rules.mk
include rrsdr/rules.mk

.PHONY: all clean install test check-deps
all: check-deps $(BUILD_HEADERS) $(bins)

check-deps:
	@$(PKG_CONFIG) --exists librustyaxe librrprotocol glib-2.0 rustyrig-worker || { echo 'Missing RustyRig SDK (librustyaxe-dev, librrprotocol-dev, rustyrig-dev)' >&2; exit 1; }

$(BUILD_HEADERS):
	@mkdir -p $(dir $@)
	@printf '/* Standalone receiver bridge build options. */\n#pragma once\n' > $@

install: all
	@install -Dm755 $(BRIDGE_HOST) "$(DESTDIR)$(LIBEXECDIR)/$(notdir $(BRIDGE_HOST))"
	@set -eu; for mod in $(rrbridge_modules); do \
		install -Dm755 "$$mod" "$(DESTDIR)$(MODULEDIR)/rrbridge/$${mod##*/}"; \
	done
ifeq ($(USE_RTLSDR),true)
	install -Dm755 bin/rrsdr "$(DESTDIR)$(LIBEXECDIR)/rrsdr"
	install -Dm644 packaging/60-rustyrig-rtl-sdr.rules "$(DESTDIR)$(PREFIX)/lib/udev/rules.d/60-rustyrig-rtl-sdr.rules"
	install -Dm644 packaging/rtl-sdr-blacklist.conf "$(DESTDIR)$(PREFIX)/lib/modprobe.d/rustyrig-rtl-sdr.conf"
endif

test: check-rrbridge-native test-rrbridge-websdr test-rrbridge-iq-audio test-rrbridge-fmdx test-rrbridge-fmdx-mp3 test-rrbridge-kiwi-iq test-rrbridge-ubersdr-audio test-rrbridge-ubersdr-pcm4 test-rrbridge-startup

clean:
	rm -rf $(BUILD_DIR) bin

# rrpk builds every source repository through the same entry points.
.PHONY: world deb
world: all

deb:
	dpkg-buildpackage $(if $(filter 1,$(RRPK_INCREMENTAL_PACKAGE)),-nc,) -us -uc -b -j$(or $(DEB_BUILD_JOBS),4)
