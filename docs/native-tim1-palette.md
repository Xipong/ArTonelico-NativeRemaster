# Owned TIM1 palette preparation (experimental, not wired into rendering)

`native/at1_tim1_owned.hpp` prepares an independently owned, lossless resource for
one deliberately narrow format: the five indexed TIM1 atlases in the pinned JP
B01 pack. It accepts only the exact 256-entry RGB555/STP CLUT, zero origins and
256×256 indexed8 plane layout. The parser checks all block extents and copies the
palette and raw index plane. It preserves STP bits rather than inventing an alpha
conversion. Unsupported layouts and allocation failure leave the caller's prior
output unchanged.

The CLUT permutation is compared against original function `0x109798` on all five
private atlases. The real `0x10CAA8` loader selects TIM1 `0x10A3A8` for these names;
its palette service `0x109C24` uses this permutation for 256 colors. Its optional
palette color transform depends on runtime global `0x58EBA8`. That global is zero
in the pinned ELF, but this helper does **not** implement nonzero runtime palette
transforms. A future caller must establish this condition or retain the original
path. This is not a blanket replacement for every TIM1 palette service.

`palette_transfer` emits an owned 608-byte palette-only GIF stream: the original
96-byte transfer descriptor followed by the permuted 512-byte 16-bit CLUT. Actual
source function `0x33E018` is exercised for destination blocks 0, 32, 512 and 16383;
its descriptor and the source-permuted payload must match byte for byte. The
stream uses PSMCT16, DBW=1 and a 16×16 transfer rectangle. A destination above the
14-bit GS block field is rejected. Destination allocation and lifetime remain the
caller's responsibility. The helper does not dispatch the stream, reserve VRAM,
upload the indexed plane, synchronize GS resources, or prove a rendered frame.
Raw indices are not claimed to be a GPU-ready upload layout.

## Tests

`test_tim1_owned_contract.py` needs no game data and covers synthetic STP bits,
permutation, immutable stream ownership, malformed extents, invalid destinations
and allocation failures. `test_native_tim1_palette.py` additionally requires:

- `AT1_ELF`: pinned private JP executable;
- `AT1_SYSTEM_MENU_GENERATED`: original generated unit sources;
- `AT1_ANIMATION_PAK`: validated private disc container.

The latter validates the profile, embedded boot file, disc source identity and
B01 pack hash, extracts five bounded TIM members into its temporary directory,
and runs the original palette and descriptor routines under ASan/UBSan. Allocator,
free and memcpy are controlled fixture boundaries. Original code/data is read
from private inputs, not committed. Both source slices are digest-pinned. This is
source parity, not live GPU acceptance or high-refresh interpolation. No gameplay
time, saves, renderer defaults or runtime wiring are changed.


## Source-backed indexed-plane stream

`image_transfer` now also emits the independently owned 96-byte descriptor plus
65536-byte indexed plane for this exact format. Actual source padding service
`0x108E58` is run on every private atlas with the loader's 256×256, two-nibbles-per-
pixel inputs. Its returned dimensions and every output byte match the owned raw
indices; this is not a guessed swizzle or generic TIM upload strategy.

The source image state service `0x10A234`, its dimension/log2 services
`0x109F70..0x10A064`, and `0x33E018` run with the original image-type constants:
PSMT8=19, CLUT PSMCT16=2, DBW=4 and dimensions 256×256. The emitted descriptor and
payload are compared byte for byte with the native stream for all five atlases.
Additional destination blocks 32, 512 and 16383 exercise descriptor encoding only.
The last value is **not** asserted to have enough remaining VRAM for an image.
The helper checks field width, not allocation: a future dispatcher must reserve
the complete swizzled VRAM footprint, prevent overlap and enforce resource fences.
No VRAM allocator, transfer execution, sampled TEX0 state or visible GPU frame is
provided by this checkpoint. Runtime remains unchanged and the original path is
still required until those separate gates are satisfied.

The private source execution explicitly rejects nonzero color callbacks instead
of emulating them. Allocation failure, invalid image sizes/destinations and owned
output lifetime are also covered by the portable synthetic test.
