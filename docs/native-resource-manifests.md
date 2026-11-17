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

Cold boot now transfers its already-read file allocation through
`Package::load_owned` after the same authentication and structural admission as
`load(span)`. It no longer allocates a second complete blob just to retain those
bytes. The borrowed-span API remains available and still makes its own copy.

Unknown names, explicit raw `.lzr` requests, missing or mismatched packages and
unsupported boot executables keep the original loader path. After the original
allocator has run, an inconsistent frame, output pointer or destination is fatal
rather than an attempt at a second allocation. Existing state-v12 pending frames
retain the package digest; a different package cannot resume them. Legacy states
disable native interception until the next cold reset.

The same production instrumentation also binds the original general LZR
decoder. Its token loop now uses bounded host copies/fills while preserving the
original allocator, registers, exact instruction budget and preemption
continuations. This path handles compressed resources beyond the selected
predecoded package; raw `.lzr` requests still retain their original borrowed
compressed-byte ownership. See [native-lzr.md](native-lzr.md) for the recovered
ABI, transactional batch admission and actual-AOT differential checks.

Native here means the already established resource read/decompression consumer
works from host-owned decoded data. This change generalizes that live consumer.
TIM2 interpretation, VRAM/CLUT transfers and rendering still use the compatibility
runtime. The content-evidence slice below connects authenticated source candidates
to the existing renderer without claiming EE pointer lineage or introducing a
native scene renderer. A matching texture key alone is never source evidence.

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
opaque or malformed data in the inventory. Static GPU associations remain
`unresolved`: the runtime's conditional exact-content observation is not a
precomputed producer-to-draw association and is not written back into receipts.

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

## Source candidates → upload content → renderer consumer

The generated `PackageBinding` now carries the reviewed FP `root_name` in addition
to its source coordinates. `Package::load` derives each `Asset::asset_id` using the
same canonical JSON/SHA-256 rule as `asset_registry.asset_id`: ancestry
`["RPK.BIN", root_name]` plus the original `.tm2.lzr` name. No per-font IDs,
texture numbers, TBP/CBP guesses or content-hash aliases are added. Dense package
ordinals are not source identities. A binding without ancestry can still read its
package but cannot publish an original AssetId.

`Session::configure` publishes an immutable authenticated candidate snapshot using
`at1_resource_identity.hpp`. It retains the package digest, root ordinal/sector,
member-table offset, member source name/sector/compressed size and exact TIM2
bytes. The snapshot owns its bytes across boot/render threads; it never borrows a
guest allocation. Allocation failure drops this optional evidence, not a valid
native loader or GS rendering. AT1RES01 bytes and serialized state are unchanged.
Repeated `Package::source_catalog()` calls on the boot owner reuse the same
immutable snapshot instead of cloning all TIM2 payloads again. Reload clears that
package's cached snapshot; an already published snapshot retains its own bytes.
There is still one independent payload copy in the first snapshot, not a claim
that Package and render catalog share vector storage.

The real renderer's `queue_upload` binds the snapshot when source-named DDS files
are indexed or `PS2_AT1_SOURCE_TRACE=1`. Ordinary no-pack and GS-key-only runs do
not enable a new source shadow/scan. The existing HD consumer records actual
physical upload bits, local copies and loaded CLUT slots. `source_match` compares
**every logical image bit and every selected latched CLUT entry** with supported
package candidates; it does not compare a texture hash or read current palette
VRAM in place of the historical slot.

| Result | Meaning and consumer behavior |
| --- | --- |
| `unique_package_content` | Exactly one supported candidate in the selected package matches; its stable source-named DDS may participate in the existing resolver |
| `ambiguous` | Identical supported candidate content has multiple identities; no source-named DDS is selected |
| `unresolved` | Unknown bits, changed palette/image, missing catalog or unsupported layout; source naming is unavailable, existing GS-key selection/fallback remains |

Current admitted source layouts are single-picture, one-level, full power-of-two
TIM2 CT16/CT16S, CT24, CT32, or T4/T8 with a single explicit RGBA32 CSM-bit-zero CLUT. Indexed storage
may relocate to the corresponding high-byte/nibble GS format. Crops, mipmaps,
compound CLUT banks, unsupported pixel/palette layouts and unknown GS
interpretations are not guessed. Unknown transfer/copy formats abandon shadow
knowledge; unknown CLUT loads abandon the destination slot's knowledge. Actual GS
operations remain unchanged. Draw planning retains physical feedback refusal and
immutable upload-arena ownership. Optional evidence/replacement allocation failure
returns the plan to original GS rendering.

Direct colour is compared in native logical 16/24/32-bit form, without RGBA
expansion, TEXA conversion or CT32 aliases. CT16 and CT16S can use either physical
layout when their logical bits match; CT24 reads only low24 and does not require
the independent high8 plane to be known. The legacy PCSX2-key implementation
still does **not** admit CT16/CT24. `lookup` now considers that key and proven
source identity independently, so the lack of a legacy hash cannot block a
source-named DDS. `computed_key` remains the legacy key (empty on this route);
the selected replacement's identity is `Image::key`. Both selectors still feed
the same RU → fixes → HD resolver, cache and existing draw planner.

`plan_hd` is the real renderer consumer, not an unused catalog facade. It chooses
source-named DDS files through the same resolver and uploads their blocks into the
existing per-submit arena. [Texture overrides](texture-overrides.md) specifies
cross-naming language priority. Bounded `[native-source]` messages explicitly say
`evidence=unique-package-content` and `direct2d=0`.

This is **content equivalence inside a reviewed package**, not proof that a GIF
pointer originated at one particular EE allocation or that the same bytes do not
exist elsewhere on disc. The original game's upload producer, scene lifetime,
UV/alpha/filter/blend contract and live 2D pixels have not been observed by this
slice. Therefore no direct native 2D replacement is installed. Static receipt
`gpu.status` stays `unresolved` rather than certifying invented provenance.

### Focused checks on the working-tree candidate

```bash
# Portable Package/Session + actual native GPU owner (fake WGPU API).
python -m unittest discover -s tests -p test_resource_provenance.py -v
# Strict ASan/UBSan; use an installed compiler with sanitizer runtimes.
CXX=g++ AT1_RESOURCE_SANITIZE=1 python -m unittest discover -s tests -p test_resource_provenance.py -v
# Optional original retail source, read-only; path is not a runtime default.
AT1_SOURCE_PAK=/path/to/disc.at1pak python -m unittest discover -s tests -p test_resource_provenance.py -v
```

The local read-only retail check passed: ISO9660 discovered `RPK.BIN` at LBA
258102, actual boot ELF matched, the profile's FP descriptor selected
`fpack/font.fp`, its SHA-256 matched
`7f3c4a8d316ee10c0524a220a26594274c54286eb8ae95bf1b37f67d77630017`,
and all nine original compressed hashes and decoded TIM2 payloads matched the
unchanged bundled package. Only the required CRC-checked PAK blocks were read;
this is not a new hash of the entire disc.

Previous-iteration focused results (before the direct-colour extension): provenance **2 passed**, **453 C++ content/planner checks
plus 16 automatic-source-key/default-no-shadow checks**; strict GCC ASan/UBSan
repeats both C++ modes (**1 passed, 1 original-PAK case skipped**, as
that read-only source check was already run normally). The first Clang sanitizer
attempt could not link its missing ASan runtimes; GCC was used rather than
installing a toolchain or weakening sanitizer flags. Native-resource manifest
regressions: **10 passed** (392 session and 410 package checks). Existing overrides:
**11 passed** normally and under strict ASan/UBSan. Complete native GPU-owner CPU
suite: **8 passed, 1 optional external-HD-pack skip**.

The controlled transfer/planner fixture resolves eight simple retail fonts and
refuses the ninth's compound 32-colour CLUT by metadata, plus exercises three
arbitrarily named synthetic T4/T8/CT32 assets. It checks stable filename selection,
VRAM relocation, RU/fix/HD priority across naming styles, corrupt-priority fallback,
feedback, ambiguity, unknown writes/copies/CLUT loads, changed pixels, historical
palettes and reset. The test chooses a legal transfer pitch: original HYM headers
contain TBW=0, so their actual guest upload pitch is specifically **not** inferred.
The AOT allocator completion and WGPU boundary remain controlled fixtures. No live
GPU/game/JP-RU visual acceptance, FPS measurement or native direct-2D proof is
claimed; combined runtime build belongs to parent integration.

### Direct-colour implementation-sprint check

The new narrow case can run without the retail/source audit:

```bash
# From tests/, inside the workspace agent-storage wrapper.
python -m unittest test_resource_provenance.ResourceProvenance.test_direct_color_source_replacements_without_gs_key -v
```

This case compiled the current native consumer and actual GPU owner with its fake
WGPU API and passed **199 CPU checks**: synthetic producer → real Package/Session
→ CT16/CT16S/CT24/CT32 uploads → source selection → real `plan_hd`/arena dispatch.
It covers absent legacy hashes, RU/fix/HD selection, corrupt-RU refusal, relocation
without a second DDS read, CT24 high8 independence, ambiguity, unknown last pixels,
changed bits, crop/mip refusal, reset, owned intake without a blob copy and cached
snapshot lifetime. Original retail bytes are unchanged. No native GPU draw,
Windows rebuild, full regression suite, benchmark or live-game result is claimed;
those remain for consolidated QA after the implementation lanes settle. The
manifest format/profile did not change and needs no regeneration for this patch.
