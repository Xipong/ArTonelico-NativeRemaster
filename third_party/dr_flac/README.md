# dr_flac decoder

The native music catalog uses the integer PCM decoder from dr_flac 0.13.5.
Its source is [mackron/dr_libs at c2d31fed](https://github.com/mackron/dr_libs/blob/c2d31fed078120f67263fd36237c0dcaae6bc07b/dr_flac.h).
The original header has SHA-256 `bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546`.

The [runtime header](../../upstream/runtime/runtime/src/iop/vendor/dr_flac.h)
contains the native FLAC reader, CRC validation, seeking and integer PCM output.
The catalog opens the platform's native file path and transfers stream ownership
to the decoder. It accepts stereo 48 kHz audio at 16 or 24 bits and converts
24-bit samples at the mixer boundary.

The project uses upstream's MIT No Attribution (MIT-0) option. Both upstream
license notices are preserved in the header. The chosen license is also
available in [LICENSE](LICENSE).
