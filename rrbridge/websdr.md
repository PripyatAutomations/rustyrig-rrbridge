# Classic WebSDR connector (experimental)

This native C bridge targets the older PA3FWM WebSDR transport, **not**
OpenWebRX or KiwiSDR. It is receive-only. The module does not access
the public WebSDR directory or automatically contact any public stations.

## Permissions

The original WebSDR client and individual receiver operators may restrict
alternate clients. Get explicit station-operator approval before connecting.
The bridge refuses to start unless `allow-alternate-client=yes` is set
for the named endpoint. A public listing is **not** evidence of approval.
Never automate probing or bypass a server's HTTP 403/429 response.

## Example configuration (authorized receiver only)

```ini
[bridge]
modules=auto

[bridge:approved-websdr]
driver=websdr
host=approved.example.org
port=8901
secure=yes
path=
frequency=7100000
mode=USB
allow-alternate-client=yes
```

The address above is **placeholder-only**, not an actual SDR.
Optional settings include `proxy` via the normal shared bridge
configuration. The host requires an optional RustyAxe HTTP backend
for asynchronous tuning; the WebSocket uses the native transport.

## Status and limitations

* WebSocket audio transport: `/~~stream?v=11`; only native receive.
* HTTP tune requests: `/~~param`, with independently confirmed USB
  mode. Frequency readback is *command-only*, not hardware-measured.
* Parser: basic control, G.711 A-law, silence and stateful compressed
  128-sample frames, bounded to 8 KiB. Unsupported compressed states
  fail closed instead of producing invented audio.
* Source PCM enters the normal RustyRig bridge IPC and downstream
  sample-rate conversion, not a custom audio playback path.
* No server-authenticated session/cookie negotiation has been validated.
* No live station handshake, complete audio fidelity, or RF waterfall
  interoperability has been certified.
* No proprietary original JavaScript, proprietary coefficients, or
  browser client is bundled.

## Verification gates

`make test-rrbridge-websdr` exercises the independent C parser with
synthetic data. GitHub's common smoke additionally runs it with UBSan.
Passing these tests confirms the fixture's memory safety checks, **not**
a working end-to-end receiver.

Before enabling this driver as Native RX in the directory, obtain a
receiver owner's permission and a redistribution-allowed packet trace.
Validate handshake, full stream/control framing, tuning state, real
decompressed audio versus an independently captured reference, reconnect
and policy rejection. Add fixture-based mode/codec tests and a full SDK
module build. Until then the driver is experimental and does not receive
an automatic public catalog Connect action.

## Public interoperability references

* Independent ESP client: https://github.com/barisdinc/qo100-esp-radio
* Independent Android client: https://github.com/natsuru-san/WebSDR
* Community WebSDR interoperability discussion:
  https://github.com/aethersdr/AetherSDR/issues/3613

These are protocol references, not code dependencies or grants of permission
to copy/relicense another client's implementation.
