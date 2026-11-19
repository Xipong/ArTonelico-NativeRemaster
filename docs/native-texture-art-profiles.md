# Content-bound texture art profiles

Model materials and painted 2D replacements no longer have to share one filtering
choice. No automatic classification by texture size, PSM, address or primitive is
performed. Existing packs without a sidecar retain their exact behavior.

Beside an authored DDS put `<filename>.at1style`, at most 512 bytes:

```
AT1STYLE1 <normalized-key> <width> <height> <format> <base-sha256> <profile>
```

Formats are 1=BC1, 2=BC2, 3=BC3, 4=RGBA8, 5=BGRA8. The lowercase SHA256 covers only
the exact parsed base payload bytes, not the DDS header or unused mip levels.
Dimensions and format must match the validated DDS header; the key must equal the
selected file's normalized lookup key. Any stale/malformed profile rejects that
selected DDS instead of falling through to a lower-priority language/artwork.

- `painted2d`: sample authored replacement texels with nearest taps, even when
  the original GS material requested bilinear. This avoids an extra blurred
  edge/alpha mixture after offline authoring. No sharpening or pixel rewriting.
- `model`: preserve the original material's filtering, including bilinear when
  requested. This does not globally force smoother or sharper model materials.

RGBA/alpha payload, UVs, original CLAMP behavior, palette, atlas coordinates and
material blend/depth state are unchanged. Nearest does not remove halos already
baked into an authored image or BC compression; those require artwork changes.
Profiles are authored choices, not a claim that content-key filenames identify
unique game objects. Existing `asset-<id>.dds` names additionally require the
runtime's unique package-content source match as before.

## Runtime ownership

The profile is loaded and checksum-verified on the existing cold DDS intake path,
before any resident cache eviction. Hot lookups use the immutable admitted image;
changing a profile requires reconfigure/restart. Higher-priority localization or
native corrections never inherit a lower-priority file's profile.

The policy travels in bit 8 of word 7 in the selected HD descriptor; the low byte
remains the DDS format. GS setup flags and guest TEX1 are NOT mutated. Routes that
do not consume the replacement descriptor cannot accidentally apply this policy
to stock textures. Native replacement sampling and the PC-scene sampler honor
the bit. BC format admission and compressed block-size checking remain the native
renderer owner's responsibility. No legacy renderer, replay backend or alternate
compatibility presentation route is restored.

## Validation

- Real Consumer/parser/cache: 560 checks, ASan/UBSan; unchanged payload/alpha,
  wrong key, geometry, format, SHA, oversized/trailing/unknown profiles refused;
  layer precedence and pinned/hot cache lifetime preserved.
- Existing override suite: all 11 tests pass, including allocation-failure
  retries and one-base-allocation DDS intake (no new payload-sized allocation).
- Historical main SwiftShader sampler evidence: eight BC3/RGBA8 cases passed; painted
  nearest retains exact authored transparent red instead of blending adjacent
  green/alpha; model respects both original nearest and bilinear on both routes.
- No full game/Windows visual acceptance is claimed.

Run `pytest tests/test_texture_style.py` (optional `AT1_HD_SANITIZE=1`) and
`python -m unittest discover -s tests -p test_author_hd_art_profiles.py` with Pillow/numpy.

## PR3 restoration

Restored from main a200f49 onto PR3 f5a7d40: typed profiles, exact sidecar checksum
admission and descriptor-only policy, plus the profile/atlas-aware authoring tool.
Main's battle-name descriptor nearest bit is retained; no broader battle artwork
filter change is introduced. PR3's native scene_arena binding name is preserved
in the source contract test. Renderer shader changes are a separately integrated
PR3 change, not a dependency on a legacy backend.

Focused restoration validation: 16 authoring tests, 560 real Consumer checks under
ASan/UBSan, two profile/descriptor tests, and the existing override suite. Previous
main offscreen evidence above is not a claim of a new PR3 gameplay run.
