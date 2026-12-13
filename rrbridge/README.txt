rrbridge
--------

This provides a connector for external media/slicing from SDR.

Currently we provide the following plugins:

	kiwisdr		Online KiwiSDR receivers


Planned plugins:
	websdr		Experimental native receive-only (operator permission required)
	rtl_tcp		Support for rtlsdr via rtl_tcp
	ka9q		Support for ka9q bits

This stuff is quite immature and will likely have bugs. Let me know if you find any.

Please be considerate if using public SDRs, we really don't want to be blocked from using them!


- rr

Classic WebSDR is NOT an automatically usable public receiver protocol.
The experimental bridge requires [bridge:<name>] allow-alternate-client=yes,
which should be configured only with explicit station operator permission.
The first revision supports USB tuning and audio packet decoding; it has
not been certified against a live permitted WebSDR. There is no RF waterfall,
no browser client bypass, and no runtime Python/Node requirement.
