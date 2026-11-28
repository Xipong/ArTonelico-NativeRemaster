# dr_flac vendored decoder

Official upstream: https://github.com/mackron/dr_libs
Pinned commit: `c2d31fed078120f67263fd36237c0dcaae6bc07b`
Pinned file: https://github.com/mackron/dr_libs/blob/c2d31fed078120f67263fd36237c0dcaae6bc07b/dr_flac.h
Unmodified `dr_flac.h` SHA-256: `bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546`
Header version: 0.13.5 (upstream labels release date TBD).

License choice: **MIT No Attribution (MIT-0)**, upstream alternative 2. Full
original notices remain in the header; the selected license is copied to LICENSE.
This is not the differently worded traditional MIT license.

Only dr_flac is imported. No encoded music or game assets are vendored. The
implementation is compiled exactly once, in native_lossless_music.cpp. Native
FLAC only (`DR_FLAC_NO_OGG`), with default CRC verification enabled. The catalog
accepts only stereo 16-bit 48000-Hz source, making s16 decoding bit-exact rather
than truncating a higher-bit-depth source. Other formats fail explicitly.

The sole decoder header is [runtime/src/iop/vendor/dr_flac.h](../../upstream/runtime/runtime/src/iop/vendor/dr_flac.h)
in the runtime tree. The native audio source/provenance inventory and tests pin
that same header, including in standalone runtime builds. This directory retains
the upstream provenance and license, not a second copy of the decoder.
