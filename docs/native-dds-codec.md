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

Native callers can build `View` directly, so texel indexing does not rely on the
parser's 8192-pixel dimension limit. Width rounding and row offsets use widened
arithmetic before checking the supplied words. This fixes an existing CPU path
where an extreme borrowed-view width or row could wrap to the first BC block,
or wrap the end check before an out-of-bounds read. The regression uses tiny
spans with extreme geometry, partial edge blocks, and truncated alpha/color
blocks; it fails with the old arithmetic and passes under ASan/UBSan. Valid DDS
pixels and the production shader contract are unchanged.

## Bounded file intake

`native/at1_dds_file.hpp` supplies `at1::dds::File`. Opening it validates an extent
of at most 128 MiB and reads only the 128/148-byte header. Its `layout()` lets a
caller decide its own memory budget before allocating any image payload.
`read_base(span<uint32_t>)` reads once, directly into exactly sized caller-owned
storage and checks the opened extent again before returning. Declared mip tails
are checked for extent but are not read or copied. A supplied byte counter also
records partial failed reads.

`Consumer::lookup` now uses this reader. Replacement metadata is filled before
payload publication. The consumer still owns budget refusal, temporary pin
pressure, negative-cache entries, LRU and the final shared image. The reader
does not evict, publish, choose a replacement layer or allocate a second payload.
On read failure the caller must discard the destination rather than publish
partial bytes.

The existing texture-override intake tests cover one base-sized allocation,
header-only budget/pin refusal, pin-release retries, file truncation/growth at
the actual payload allocation, byte accounting and preserved residents after
allocation failure. They exercise this reader through production lookup.
