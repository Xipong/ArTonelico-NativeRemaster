# Native resource packages and source bindings

The existing AOT resource-loader seam now reads a generated manifest instead of
embedding the nine-font package's size, count and source coordinates in C++.
`config/native-resource-profile.json` is the reviewed binding for the current
SLPS-25604 executable. It owns the exact ELF digest, FP descriptor table, loader
instructions, AOT body hashes and allocator/stack ABI. These are game-version
bindings; GS hardware constants are unaffected.

`tools/resource_profile.py` validates that profile and generates
`native/at1_resource_manifest.hpp`. The default still selects the existing nine
font TIM2 resources in `game-data/fonts.at1res`, with the original
`b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071`
SHA-256 and 159008-byte binary. No original game data is modified.

## Actual consumer and compatibility boundary

The production `Session::prepare` handles logical resource names at the original
loader entry. It reads one bounded guest string and searches a sorted package
index. A match returns the decoded size; the instrumented AOT code still calls
the original guest allocator. `Session::finish` copies the authenticated TIM2
bytes into that guest allocation at the verified continuation, retaining the
original free/lifetime owner, output size, call frame and native copy budget
accounting.

Unknown names, explicit raw `.lzr` requests, missing or mismatched packages and
unsupported boot executables keep the original loader path. After the original
allocator has run, an inconsistent frame, output pointer or destination is fatal
rather than an attempt at a second allocation. Existing state-v12 pending frames
retain the package digest; a different package cannot resume them. Legacy states
disable native interception until the next cold reset.

Native here means the already established resource read/decompression consumer
works from host-owned decoded data. This change generalizes that live consumer.
TIM2 interpretation, VRAM/CLUT transfers and rendering still use the compatibility
runtime. It does not introduce a native scene renderer or infer an original
resource-to-GPU relationship from a matching texture key.

## Producing another selected package

The producer accepts an exact FP root name and optional member patterns. It
discovers the root resource table, follows the current ELF's validated FP
descriptors, retains original source/member ordinals, decodes selected LZR
members, and compares every payload with independently extracted TIM2 references.
The existing AT1RES01 binary format remains unchanged.

```bash
python tools/build_native_resources.py \
  --elf /path/to/SLPS_256.04 \
  --rpk /path/to/RPK.BIN \
  --references /path/to/independent-decoded-resources \
  --root-name fpack/font.fp \
  --include 'res/TIM/font/AT_FONT*.tm2.lzr' \
  --output /fresh/output/fonts.at1res \
  --receipt /fresh/output/native-resource-package.json \
  --manifest-header /fresh/output/at1_resource_manifest.hpp
```

Paths must be fresh and nonoverlapping. An unrecognized format, malformed
container, unsafe/ambiguous name, invalid extent, changed source or reference
mismatch refuses production. The selected package's compressed source container
and every encoded/decoded member are hashed. There is no lossy conversion,
palette rewrite or implicit texture replacement.

To activate a reviewed output for a build:

1. Place the producer receipt at `config/native-resource-package.json`.
2. Place the generated header at `native/at1_resource_manifest.hpp`, with the
   matching runtime include mirror. Stage the matching native resource sources.
3. Re-run the source-bound AOT instrumentation and normal build/export flow with
   the newly produced package. Build receipts pin the manifest, selected receipt,
   source profile and producer dependencies together.

The source profile's `default_package` remains the unchanged legacy baseline.
Selection is an explicit build input and requires a rebuild. Runtime never reads
`native-resource-package.json`, nor does it accept a digest supplied beside an
unknown package as permission to load it. Changing only the package or only the
generated header fails the binding. Removing the optional selected receipt
returns the build to the default once its default header is regenerated.

The header can also be regenerated independently from a complete receipt, with
the package bytes checked before writing:

```bash
python tools/resource_profile.py \
  --receipt /fresh/output/native-resource-package.json \
  --blob /fresh/output/fonts.at1res \
  --output /another/fresh/at1_resource_manifest.hpp
```

The native reader authenticates the complete blob before metadata-driven
allocation, then independently checks row and payload bounds, counts, duplicate
names, source overlap, reserved fields, decoded hashes and TIM2 picture/image/CLUT
extents. Package and asset limits remain explicit safety bounds, not expected
retail texture counts. TIM2 validation checks the envelope; it does not claim to
decode unsupported pixel layouts.

## Source inventory and identity

`tools/asset_registry.py` reuses the existing ELF/RPK/FP/LZR readers. Original
resource identities are hashes of archive ancestry and source path, independent
of mutable content hashes and VRAM locations. The package receipt records that
identity, root/member ordinals, source sectors, compressed and decoded hashes,
and final payload offsets. Subsetting a package preserves source identities and
source ordinals while assigning dense package ordinals.

The resource CLI can export an inventory alongside its existing translation
catalog:

```bash
python tools/artonelico_resources.py asset-catalog \
  --root /path/to/extracted-disc \
  --profile config/native-resource-profile.json \
  --prefix res/TIM/font/ \
  --out /fresh/output/assets.json
```

`Source` still computes its existing complete RPK source binding; the prefix
limits imported/decoded records, not that initial source-hash pass. Large assets
are hashed by streaming and left unimported. Unsupported data remains explicit
opaque or malformed data in the inventory. GPU associations remain `unresolved`
until actual producer-to-draw evidence is recovered.

## Portable verification

```bash
python -m unittest discover -s tests -p test_native_resource_manifest.py -v
AT1_RESOURCE_SANITIZE=1 python -m unittest discover -s tests -p test_native_resource_manifest.py -v
```

The suite compiles the real C++ reader/session against current runtime headers.
It loads the unchanged bundled nine-font package and independent synthetic
packages of one, two and twelve resources. Corrupted blobs and malformed
metadata rebound to a new test digest exercise both trust checks and structural
checks. Tests also cover exact-name fallback, controlled allocator continuation,
pending capacity, state compatibility, stale/mismatched selected receipts,
generated header parity and discovery of actual ELF FP descriptor coordinates.

The Session fixture provides allocator completion in isolated RAM. It does not
execute the original AOT allocator or prove a complete game run. The real font
blob and ELF are read-only. Original RPK source regeneration, real GPU rendering,
JP/RU visual comparison, saves and performance still require the complete local
game/test environment. No FPS improvement is inferred from these CPU tests.
