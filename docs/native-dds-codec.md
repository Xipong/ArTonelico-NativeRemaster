# Native DDS codec and intake

`native/at1_dds.hpp` is a standalone image boundary. It includes no resource
catalog, source identity, VRAM tracking, filesystem or renderer code.

- `at1::dds::header_size(prefix)` determines whether a 128-byte DDS header needs
  the 20-byte DX10 extension.
- `at1::dds::inspect(header, total_bytes)` validates the same complete DDS
  envelope as the runtime and returns width, height, format, base-level offset
  and base-level byte count. It allocates no payload. The total extent includes
  every declared mip, even though the current renderer consumes only the base.
- `at1::dds::View` borrows the base-level words. `decode_texel(view, x, y)` returns
  the existing RGBA value, including raw pack alpha and exact BGRA channel order.

Existing `at1::hd::parse_dds` and `decode_texel` use this implementation. The
memory parser remains an owning convenience wrapper with replacement metadata;
native tools can inspect or sample an image without constructing an HD consumer.
The file path in `Consumer::lookup` also uses the same layout admission.

Format behavior is unchanged: BC1/BC2/BC3 UNORM and the existing tightly packed
RGBA8/BGRA8 UNORM forms. sRGB, typeless, premultiplied, ambiguous masks, array/
cube/volume and malformed mip envelopes are rejected. No artwork, alpha scale,
interpolation arithmetic or GPU shader changed during codec extraction.

The existing lossless-DDS fixture checks raw formats and envelope refusal. The
Pillow differential compares actual parser/CPU decode and the production WGSL
arithmetic for BC formats. Consumer intake/budget tests separately cover cache
ownership and publication; a standalone decoder does not grant a texture lease.
