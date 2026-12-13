// SPDX-License-Identifier: GPL-2.0-only
#include "../kiwi.retry.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(rr_kiwi_http_rejection("WebSocket HTTP handshake rejected (403)")==403);
    assert(rr_kiwi_http_rejection("Kiwi WebSocket: WebSocket HTTP handshake rejected (429)")==429);
    assert(rr_kiwi_http_rejection("WebSocket HTTP handshake rejected (503)")==503);
    assert(!rr_kiwi_http_rejection("WebSocket TCP connect failed"));
    assert(!rr_kiwi_http_rejection("WebSocket HTTP handshake rejected (403"));
    assert(!rr_kiwi_http_rejection("WebSocket HTTP handshake rejected (403)junk"));
    assert(!rr_kiwi_http_rejection("WebSocket HTTP handshake rejected (00)"));
    assert(rr_kiwi_terminal_http_status(401));
    assert(rr_kiwi_terminal_http_status(403));
    assert(rr_kiwi_terminal_http_status(429));
    assert(!rr_kiwi_terminal_http_status(503));
    assert(rr_kiwi_retryable_http_status(503));
    assert(rr_kiwi_retry_seconds(0)==1);
    assert(rr_kiwi_retry_seconds(6)==64);
    assert(rr_kiwi_retry_seconds(7)==300);
    puts("PASS: Kiwi explicit proxy denials stop retries; connection failures do not masquerade as bans");
    return 0;
}
