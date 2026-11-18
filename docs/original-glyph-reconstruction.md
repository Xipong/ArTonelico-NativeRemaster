# Original-style battle glyph reconstruction

HP/MP's existing authenticated source-atlas consumer (`battle_glyphs::render_stat`)
now produces a 4x-density Canvas without changing the 26x14/28x14 logical slots,
source cell advances, palette, frame, HP fill, live positioning, tint or opacity.
This is not a new font, a neural model, or a global sharpening filter.

Two edge-directed 2x passes choose matching neighbor samples at diagonal runs.
They never interpolate face color into the dark rim. Transparent RGB is ignored.
The candidate is accepted only if total alpha mass differs by at most 2% from
16 times source mass. Otherwise a monotone finite-volume coverage reconstruction
preserves each original texel's exact alpha mass, without expanding empty texels.
Inputs are bounded to 160x40, valid density1 Canvas, native alpha0..128; failure
leaves output unchanged. Authenticated atlas/P-cell checks remain unchanged.

The existing opt-in battle-stat path and material consumer select this output.
No new global option, GPU ABI or new packaged asset is required. Missing source
assets keep the original sprite. Russian names and command captions are NOT
changed: substituting Japanese stock cells would change text, not just style.

Tests: `python -m unittest discover -s tests -p test_native_original_font.py`
compiles/runs the actual header with ASan/UBSan, 500 randomized conservative
coverage cases, 100 edge-weight cases, actual HP producer, invalid source/shape
and unchanged fallback checks. Windows GPU/live battle acceptance is pending.

Private static comparison additionally used the old localized DDS
`de1fc09421e7b499-ca017aa60ebcf47d-00001e1b.dds`, SHA256
`c69bdf6798dbf11148bb13d9c11d1be275b30bb6285fce773f75c46db4389160`.
Its 4x stock-derived HP cell was sampled to the logical 26x14 source. The new
candidate changed integrated opacity by +0.160%, retained the original material
palette and looked less blurred than bilinear enlargement. This does not prove
that legacy DDS is identical to the current source-bound TIM2 or constitute live
acceptance. Retail assets/comparison pixels are not part of the source patch.
