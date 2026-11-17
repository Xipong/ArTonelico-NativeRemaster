# Native UI preparation costs

These changes reduce CPU work before an existing native UI submission. They do
not change canvas metrics, glyph pixels, GPU raster semantics, the scene sample
grid or source ownership.

* High-glyph ink bounds examine packed row extremes rather than every nibble.
  The result remains the exact nonzero bounding box used by overlap admission.
* A 14px glyph intersects at most four 16px spatial buckets. Two-pass counting
  and filling replaces the page-tiles × glyphs scan. Row-major bucket offsets
  and increasing quad reference order are byte-identical to the old stream.
* High-glyph dedup first tries the existing shared-owner identity. Otherwise a
  sampled fingerprint cheaply rejects obviously different tiles. Matching
  fingerprints **always** require full byte equality. This is a performance
  hint, never source identity or a replacement for content comparison.

The final payload word count is known before packing; capacity is reserved once
within the existing 700,000-word cap instead of repeatedly reallocating/copying
the growing atlas.

There is no persistent cross-frame cache: modified input, reused addresses and
font reconfiguration cannot reuse stale bounds, equality or ownership evidence.
The same payload cap and whole-family refusal rules remain in place.

## Checks

`test_native_ui_ink_bounds.py` compiles ASan/UBSan fixtures:

* 10,220 differential ink-bound cases against the original per-pixel algorithm;
* 2,000 random byte-identical low/high spatial streams;
* 540 deliberately colliding distinct high tiles, a different owner containing
  equal bytes, and an alias changed between calls;
* invalid canvas leaves the supplied output unchanged.

Existing Rodin converter and high-atlas 540-glyph ownership/memory tests also
cover the callers. Font data are optional private inputs, not repository data.
Microbenchmarks of these functions alone are not evidence of game FPS, GPU
throughput, Windows gameplay or Steam Deck performance.
