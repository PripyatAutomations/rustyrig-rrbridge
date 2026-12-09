# Independent RustyRig SDR transport bridge.
.DEFAULT_GOAL := all
PREFIX ?= /usr
LIBEXECDIR ?= $(PREFIX)/libexec/rustyrig
MODULEDIR ?= $(PREFIX)/lib/rustyrig/modules
BUILD_DIR ?= build
CC ?= cc
VERSION ?= 1.0.8
Q := $(if $(filter 1,$(V)),,@)
OS := $(shell uname -s)
PLATFORM := posix
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -Wall -Wextra -std=gnu11
CPPFLAGS += -I. -I$(BUILD_DIR) $(shell $(PKG_CONFIG) --cflags librustyaxe librrprotocol glib-2.0)
MEDIA_CFLAGS = $(CPPFLAGS) $(CFLAGS)
MEDIA_LDFLAGS = $(LDFLAGS) $(shell $(PKG_CONFIG) --libs librrprotocol librustyaxe glib-2.0) -lm
LIB_LDFLAGS = -shared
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
	@$(PKG_CONFIG) --exists librustyaxe librrprotocol glib-2.0 || { echo 'Missing RustyRig SDK (librustyaxe-dev, librrprotocol-dev, rustyrig-dev)' >&2; exit 1; }

$(BUILD_HEADERS):
	@mkdir -p $(dir $@)
	@printf '/* Standalone receiver bridge build options. */\n#pragma once\n' > $@

$(BUILD_DIR)/rrbridge/%.o: $(BUILD_HEADERS)
$(BUILD_DIR)/rrsdr/%.o: $(BUILD_HEADERS)

install: all
	@install -Dm755 bin/rrbridge "$(DESTDIR)$(LIBEXECDIR)/rrbridge"
	@set -eu; for mod in $(rrbridge_modules); do \
		install -Dm755 "$$mod" "$(DESTDIR)$(MODULEDIR)/rrbridge/$${mod##*/}"; \
	done
ifeq ($(USE_RTLSDR),true)
	install -Dm755 bin/rrsdr "$(DESTDIR)$(LIBEXECDIR)/rrsdr"
	install -Dm644 packaging/60-rustyrig-rtl-sdr.rules "$(DESTDIR)$(PREFIX)/lib/udev/rules.d/60-rustyrig-rtl-sdr.rules"
	install -Dm644 packaging/rtl-sdr-blacklist.conf "$(DESTDIR)$(PREFIX)/lib/modprobe.d/rustyrig-rtl-sdr.conf"
endif

clean:
	rm -rf $(BUILD_DIR) bin

# rrpk builds every source repository through the same entry points.
.PHONY: world deb
world: all

deb:
	dpkg-buildpackage -us -uc -b -j$(or $(DEB_BUILD_JOBS),4)
