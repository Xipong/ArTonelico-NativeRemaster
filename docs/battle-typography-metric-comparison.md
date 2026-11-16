# Comparing battle typography without publishing assets

`tools/compare_battle_typography.py` produces a metadata-only JSON comparison
from a locally held, authenticated original battle atlas and actual native name
canvases. It does not write images or modify either input.

```text
python tools/compare_battle_typography.py --original-atlas-extent <AT_BATTLE.tm2.lzr> --native-names <private-output-directory>
```

The original extent must match the pinned 10,267-byte SHA recorded by
[the source audit](battle-typography-source-boundaries.md). The tool decompresses
LZR locally, then accepts only a single-picture linear T4 TIM2 with RGBA32
CLUT16, no mipmaps, supported palette addressing, GS alpha0..128, and the exact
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

Four synthetic tests cover strict decoding/refusals, known alpha geometry,
4x scale-invariant metrics, empty ink, crop bounds and alpha domains. The parser
also accepted eight locally supplied, source-bound original font TIM2 pictures;
it correctly refused the ninth's unsupported 32-entry palette. Those pictures
are not the battle atlas. End-to-end original battle-atlas comparison remains
unrun until the verified original extent is accessible. No 1:1 font identity,
Cyrillic source glyphs, or live-game correctness is claimed.
