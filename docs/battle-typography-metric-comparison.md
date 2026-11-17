# Comparing battle typography without publishing assets

`tools/compare_battle_typography.py` produces a metadata-only JSON comparison
from a locally held, authenticated original battle atlas and actual native name
canvases. It does not write images or modify either input.

```text
python tools/compare_battle_typography.py --original-atlas-extent <AT_BATTLE.tm2.lzr> --native-names <private-output-directory>
```

The original extent must match the pinned 10,267-byte SHA recorded by
[the source audit](battle-typography-source-boundaries.md). The tool decompresses
LZR locally, then accepts only a single-picture linear T4/CLUT16 or T8/CSM1 CLUT256 TIM2 with RGBA32
palette, no mipmaps, supported palette addressing, GS alpha0..128, and the exact
256x128 battle-atlas dimensions. Other formats are refused, not guessed.

The native directory contains `name-0.rgba` through `name-7.rgba`, each the real
`battle_names::render` output: 256x72 RGBA8 pixels (64x18 logical pixels at 4x),
straight RGB and GS alpha0..128. Save the renderer's canvas bytes locally before
final draw tint; do not substitute a screenshot with alpha255 or an independently
recreated font image. Raw files and reports containing private paths must stay
outside Git. The tool does not enable or install a replacement.

For every name it reports thresholded ink bounds/size, alpha-weighted centroid,
alpha area, and coverage in common logical units. It also measures original
HP/MP regions and the native-name ink-height range. The default alpha threshold
is 8 of 128; `--alpha-threshold` changes it explicitly. Comparison deltas are
metrics, not a visual-similarity score: Japanese and translated strings naturally
have different contours/widths. A glyph baseline cannot be inferred from flattened
ink, and the measured ink includes visible outlines/shadows above the threshold.

This separates three questions:
1. Does the chosen native type fit its unchanged sprite box without squeezing?
2. Is its visual size/placement markedly different from neighbouring labels?
3. Does the actual game draw use the expected transform? For that separate
   question use [caption geometry tracing](caption-geometry-trace.md).

Do not automatically shift labels or alter fonts based on these numbers. Review
locally rendered crops and a real battle frame before accepting a style change.
Keep the source-bound per-draw replacement and original fallback; do not replace
the entire battle atlas or shared dialogue font to fix one category of names.

## Validation and limits

Six synthetic tests cover strict decoding/refusals, known alpha geometry,
4x scale-invariant metrics, empty ink, crop bounds and alpha domains. The parser
also accepted eight locally supplied, source-bound original font TIM2 pictures;
it correctly refused the ninth's unsupported 32-entry palette. Those pictures
are not the battle atlas. The verified original battle atlas is T8, not T4: the former T4-only comparison
correctly refused it but could not complete this check. The T8 path now applies
the same CSM1 index-bit 3/4 exchange as `gs.cpp::load_clut` and
`at1_hd_textures.cpp::Consumer::source_match`. A synthetic 256-colour test checks
every palette index against an independently grouped ordering and rejects
wrong CLUT modes/types/counts. No 1:1 font identity,
Cyrillic source glyphs, or live-game correctness is claimed.



## Original-disc comparison, 2026-11-17

A bounded read from the verified private disc recovered the exact 10,267-byte
`AT_BATTLE.tm2.lzr` extent (SHA-256
`2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e`).
Its original TIM2 is 256x128, T8, 256 RGBA32 colours and one mip level.
The original atlas and diagnostic comparison sheet stayed private.

The native canvases were regenerated with the actual current
`battle_names::render` (Git blob `460fee44b379763052b5f99ef9eaf4a4d001961e`),
including its shared family vertical envelope, not the older per-word centering.
The local exporter passed ASan/UBSan; it used the existing authenticated Rodin
em24/4x glyph data. Threshold remains alpha 8/128; dimensions are logical pixels.

| Name index | Original JP ink height | Native translated ink height |
|---|---:|---:|
| 0 | 18 | 14.75 |
| 1 | 18 | 15 |
| 2 | 17 | 12.5 |
| 3 | 18 | 14 |
| 4 | 18 | 14.75 |
| 5 | 18 | 14.75 |
| 6 | 18 | 12.5 |
| 7 | 18 | 14.75 |

Original HP/MP crops both occupy 14 logical pixels including their outline/shadow.
The private sheet visibly confirms different stroke/outline proportions between
Japanese atlas art and the native Cyrillic names. This is not evidence for a
global position offset or a font-family identity. Short Cyrillic words naturally
lack the descenders/accents of other words despite a shared baseline.

Do not simply scale every translated name to 18px: the longest current native
name already uses 60 of the 64 logical width units before its remaining safety
margins. Uniform enlargement to the Japanese height would overflow that box.
Further style work needs a deliberate outline/weight/spacing choice and a real
battle-frame review. This checkpoint changes the measurement tool, not runtime
fonts, game textures or draw placement.

File reads are bounded to the declared limit plus one byte before rejecting
excess; a concurrent file growth cannot trigger an unbounded read.
