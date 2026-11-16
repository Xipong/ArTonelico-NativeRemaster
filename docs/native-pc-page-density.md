# Native PC-page glyph density

Update: the [GPU glyph-atlas consumer](native-ui-glyph-atlas.md) now carries
quads instead of allocating this dense raster on the CPU. The sampling, logical
layout and limits below are preserved; the dense storage cost describes the
previous producer and the independent test oracle.

The existing `System → PC settings` native producer now creates a density2
canvas: logical **432 × 268**, raster **864 × 536**. Its origin, row positions,
14px logical glyph size, selector and input handling are unchanged.

Previously the 24px alpha4 source glyph was first reduced to 14px on the CPU,
then enlarged by the renderer. That lost source columns before GPU sampling.
The new producer samples the original glyph directly into a 28px raster per
14px logical glyph. This preserves more of the existing source outline; it does
not create a new font or recover detail beyond the source's 24px alpha4 tile.

The existing dense/stream native UI transport and scale-aware shader consume
this canvas without a new pipeline. It costs four times the dense CPU canvas
storage (1,852,416 bytes versus 463,104); the existing sparse transport may reduce
upload size. No frame-rate improvement is claimed. Shader overrides without
dense support still refuse through the existing original-list fallback.

## Checks

`test_native_pc_page_dense_glyph_producer` executes production
`draw_native_list` with controlled admitted RAM, a source-glyph fixture and a
recording sink. It verifies the original logical dimensions/position/row bounds,
new raster size, a thin 24px source column lost by the old density1 producer,
flush-before-submit, renderer refusal with restored original context and zero
fade. The old producer fails the density assertion. The new producer passes
13 checks under AddressSanitizer/UndefinedBehaviorSanitizer; leak detection is
disabled where the container runs under ptrace.

The unchanged production shader also passed the existing Linux offscreen
readback: **720 cases**, densities1/2/4, renderer scales1–6, CT32/CT24, dense
and sparse input, 0 pixel mismatches and 0 API errors. Broken sampling,
reduction and stream-index controls produced the expected mismatches.
Backend: Mesa llvmpipe OpenGL; Python wgpu0.33.0.

This is a quality change to the already-native PC page, **not** a battle-font
fix, a replacement of the remaining GS renderer or a Windows/game acceptance.
The component fixture does not use Windows GDI or verify the appearance of a
particular bundled font; actual game screenshots and Windows runtime remain
separate checks.
