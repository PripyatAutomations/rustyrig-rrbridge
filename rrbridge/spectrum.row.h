// SPDX-License-Identifier: GPL-2.0-only
#ifndef RR_SPECTRUM_ROW_COMPAT_H
#define RR_SPECTRUM_ROW_COMPAT_H
/* Compatibility include; canonical codec is owned by librrprotocol. */
#include <librustyrig/spectrum.event.h>
#ifdef _WIN32
#include <stdlib.h>
/* Spectrum data is on an inherited WinSock handle, not CRT fd 5. */
static inline int rr_bridge_win_spectrum_fd(void) {
   const char *value = getenv("RRBRIDGE_SPECTRUM_SOCKET");
   return value ? atoi(value) : -1;
}
#undef RR_BRIDGE_SPECTRUM_FD
#define RR_BRIDGE_SPECTRUM_FD rr_bridge_win_spectrum_fd()
#endif
#endif
