# Texture overrides and compressed-image ownership

The production `at1::hd::Consumer` now delegates replacement selection to
`OverrideResolver`. The resolver indexes filenames; the consumer still validates
uploaded GS bytes and historical CLUT state before it computes a PCSX2-compatible
key. The renderer continues to use the established GS compatibility path and
immutable per-submit upload arena. This change does not introduce a native scene
renderer. Source-named overrides now have the separate, conditional exact-content
admission contract below; a replacement key alone still does not certify an
original game asset identity.

## Exact-key selection policy

| Priority | Layer | Production runtime input | Missing exact key |
| --- | --- | --- | --- |
| 1 | Localized artwork | `PS2_AT1_TEXTURE_LOCALE_ROOT` | Try native corrections |
| 2 | Native corrections | `PS2_AT1_TEXTURE_FIXES_ROOT` | Try user HD |
| 3 | User HD | `PS2_NATIVE_TEXTURES` | Use original GS rendering |

The localization root remains independent of the optional HD pack. Selecting
Russian artwork therefore does not require enabling user HD. The launcher owns
the existing locale selection. The new corrections root is an optional runtime
input for developers; no new player setting or second configuration file was
introduced. With the new root unset, replacement precedence is unchanged.

All layers use the existing PCSX2-compatible filename normalizer. A user HD root
may contain the conventional `replacements/` directory; the other roots identify
their DDS directories directly. Invalid explicit roots, symlinks, excessive
directory entries, empty indexes and duplicate normalized names within a layer
remain errors. A duplicate key across layers is expected and resolves by the
table, independent of traversal order. Non-DDS provenance files are ignored.

Selection and load failure are separate decisions. Once a higher-priority layer
owns a key, malformed data, I/O failure or insufficient cache space returns the
draw to original GS rendering. It does not select lower-priority artwork. A bad
Russian replacement therefore cannot silently become an untranslated user HD
replacement. The original GS fallback can itself still contain original artwork;
this policy does not manufacture a missing translation.

`Consumer::override_source(key)` exposes the selected path and layer; successful
`lookup` images retain that source alongside their key and compressed blocks.
The first bounded load/rejection messages include the selected layer. Resolver
pointers expire at `configure`; images retain their own source metadata and stay
alive while their `shared_ptr` owners exist.

This is replacement provenance. A key, a DDS filename or a VRAM address is not a
proof of correspondence to an original TIM2/FP/RPK resource. Static original AssetId
associations remain unresolved. The runtime can separately establish the bounded
content-equivalence contract below; it does not infer an association from artwork
dimensions, filenames or a PCSX2 key.

## Stable source-named overrides

A DDS can also use `asset-<64 lowercase SHA-256 hex digits>.dds`, where the digest
is the suffix of the producer's `at1:<digest>` source-coordinate AssetId. This is
not a new manually maintained texture-ID table. The generated package binding
retains FP ancestry and the C++ reader reproduces the producer's identity rule.

Source naming is admitted only when `Consumer::source_match` proves one supported
candidate's full image bits and historical CLUT match the actual upload shadow.
Ambiguous candidates, unavailable source data, unknown writes, crops, mipmaps and
unsupported source layouts cannot select a source-named replacement. Existing
GS-key selection remains available independently. See the exact evidence limits
and source-to-renderer test in [native resource manifests](native-resource-manifests.md#source-candidates--upload-content--renderer-consumer).

The source selector no longer requires a successful legacy GS-key calculation.
Single-level full-image TIM2 CT16/CT16S and CT24 can therefore reach the actual
replacement planner through exact uploaded-bit evidence, although their legacy
PCSX2 hash implementations remain unsupported. No CT32 key is invented. CT24
source matching ignores the unrelated high8 VRAM plane; native 16-bit alpha bits
remain part of CT16 identity. `lookup` may return an image with an empty
`computed_key` in this case: `Image::key` identifies the selected DDS, and load,
rejection and budget diagnostics now report that selected key.

Across both naming styles the priority remains **localization → native fixes →
user HD**. Within one layer an exact GS key wins a tie over a source key. A
higher-priority source-named RU file therefore beats a lower-priority GS-key HD
file, and a higher-priority GS-key RU file beats source-named HD. Corruption or
cache refusal of the selected file returns to original GS, never a second naming
style or lower layer. Cache/payload ownership follows the selected normalized file
key; moving the original texture or CLUT to another VRAM address does not reload
that immutable source-named DDS.

The real `plan_hd` consumes the selected image through its existing compressed
arena/shader path. No direct native 2D bypass is installed. A source match is
explicitly `unique_package_content`, not EE pointer lineage or proof of uniqueness
across the whole game. Optional `PS2_AT1_SOURCE_TRACE=1` enables bounded source
messages without requiring replacements; it is not a player setting.

## Cache pressure and retry

The previous miss path handled a fully pinned cache by throwing the same exception
used for invalid DDS input. Its catch created a permanent negative cache entry.
A valid texture could therefore remain unavailable after the earlier image owner
released its reference; only `configure` restored it.

The current cache distinguishes these states:

| State | Stored data | Next lookup |
| --- | --- | --- |
| Resident | Immutable compressed image and LRU stamp | Reuse the image |
| Invalid input | Negative entry | Keep the original path until reconfigure |
| Image exceeds the fixed budget | Negative entry | Keep the original path until reconfigure |
| Temporarily blocked by image owners | Required byte count | Check current owners; retry when space can be reclaimed |

A temporarily blocked entry keeps no extra image payload. Repeated lookups while
the same pins block admission do not reopen or decode its file. When pins are
released, the consumer loads and validates the selected replacement again, evicts
unpinned images in LRU order and admits it. This retry keeps the same selected
layer; it cannot downgrade localization. Before evicting, the consumer checks
whether sufficient reclaimable space exists, so an impossible admission does
not partially empty a useful cache.

`cache_pressure` counts transient admission refusals, including allocation
failure; `over_budget` counts files whose compressed base level exceeds the
configured budget. Neither is counted as `bad_dds`. Existing `load`, `evict`,
`cachebytes` and `bad_dds` counters keep their roles. The byte budget applies to
compressed payload retained in the current consumer cache, not to all process
memory, transient input bytes or images still retained by outside owners after
reconfiguration.

Reconfiguration advances the existing generation and drops cached source
validity; the old images remain alive for existing owners. `reset` continues to
invalidate GS/CLUT source knowledge without treating immutable replacement files
as changed. Files changed on disk are deliberately not hot-reloaded implicitly:
reconfiguration is the boundary for the name index and permanent intake failures.

## Verification

Run from the SOURCE root with Python and a C++20 compiler:

```bash
python -m unittest discover -s tests -p test_texture_overrides.py -v
AT1_HD_SANITIZE=1 python -m unittest discover -s tests -p test_texture_overrides.py -v
```

The suite compiles the production resolver, parser and consumer, exercises all
eight enabled/disabled layer combinations, original fallback, lazy loading,
corrupt high-priority data, pin release and reload, fixed-budget refusals,
refusal without partial eviction, invalid/duplicate roots, reconfiguration
lifetime and generation changes. Indexed T8 fixtures also check that palette
changes select distinct exact keys, an already loaded CLUT survives later VRAM
writes, and reloading unknown palette bytes restores the original rendering
path. It
also checks canonical/runtime byte equality. Fixtures are generated in isolated
temporary directories; no game data, user save or HD pack is modified.

The locator in this suite is explicitly synthetic and linear. It establishes
resource selection, parsing and ownership behavior, not GS swizzle correctness,
GPU execution, visual translation coverage or game performance. Existing HD,
texture-localization and renderer suites remain responsible for those broader
boundaries. No FPS or GPU-memory improvement is claimed from these CPU tests.
