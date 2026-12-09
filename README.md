# RustyRig RRBridge

Independent SDR receiver transport host, plugins, and local RTL-SDR helper from `rustyrig-fw/rrbridge` and `rrsdr`.

Requires installed `librrprotocol-dev`, `librustyaxe-dev`, and `rustyrig-dev`.
Run `make -j$(nproc)`, `make test-rrbridge-startup`, or `make install DESTDIR=/path/to/stage`.
Debian: `dpkg-buildpackage -b -us -uc` after the firmware's SDK has been installed.

Optional RTL-SDR support uses `librtlsdr`, Liquid DSP, and FFTW3. The Debian package builds it explicitly.
