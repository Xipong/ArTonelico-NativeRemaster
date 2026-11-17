# Battle names: original-atlas-informed neutral style

This changes only the optional native battle-name canvas. Source descriptor
ownership, the 64x18 logical sprite box, UVs, draw placement, tint and original
fallback are unchanged. No replacement atlas or game asset is shipped.

## Evidence and chosen change

The verified original JP `AT_BATTLE.tm2.lzr` is now accessible to the strict T8
comparison tool. In all eight source name crops, the two most frequent visible
colours are opaque RGB(50,50,50) outline and RGB(255,255,255) fill, with raw GS
alpha128. Intermediate palette entries are mostly neutral greys; a few quantized
entries differ slightly between channels. This is not an exact font identity.

The previous native profile instead imposed a vertical 246-to-146 fill gradient,
a blue offset, and RGB(24,28,40) outline. Those colours were not supported by the
original name art. The new profile uses white fill and neutral RGB50 outline.
The outline radius is 7 pixels in the 4x raster, or 1.75 logical pixels.

Private comparisons tested radii 1, 1.25, 1.5, 1.75 and 2 logical pixels across
all eight actual translated names. The 1.75 profile gives a closer outline weight
while keeping margins. Approximate alpha-weighted outline/fill ratios were
1.44–1.81 in the JP art and 1.55–1.89 in this candidate. These are different
scripts and words, so the ratios are diagnostic, not a visual similarity score.
A private sheet visually compared all eight JP crops, the previous profile,
and candidate profiles. It is an atlas/canvas comparison, not a live battle.

## Geometry stays unchanged

The fixed isotropic 13/24 contour resampling and shared family vertical envelope
remain unchanged. Increasing symmetric padding while decreasing the centering
offset by the same amount leaves every body sample at the same pixel. No name
is horizontally squeezed, enlarged to fit, or shifted to imitate a JP baseline.
Only the outline footprint grows. The longest translated name still fits.

With the actual em24/4x catalog, all eight canvases passed the existing raster
bounds: visible pixels remain inside x=4..251 and y=2..69 in a 256x72 canvas.
The new profile's longest name uses x=5..250. Invalid, missing or oversized glyph
families still return false without changing the output canvas, allowing the
original source draw. Fonts outside the admitted envelope are not silently fit.

## Checks and limits

- Existing 156 independent area-sampling/transpose cases and eight-name bounds
  checks pass under ASan/UBSan.
- Existing shared-baseline/family rejection tests pass under ASan/UBSan.
- New style test checks neutral output, flat white body, RGB50 outline, the exact
  radius, invariant body centering, all eight slots and atomic fallback.
- Actual catalog extraction/render passed ASan/UBSan for all eight names; its
  CRC, JP ELF identity, Rodin identity tag and 4x raster metadata were checked.

Original assets, local glyph bytes and A/B sheets remain private. This is not
1:1 Japanese typography, a claim about font licensing, a live-game visual
acceptance, or a GPU/Steam Deck performance measurement. A real battle must
still validate draw tint, contrast against changing backgrounds and placement.
