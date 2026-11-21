# Native PC text rendering

Use this guide for the System PC page's glyphs, spacing, blurry text, missing draws or incorrect draw order. For the actual System selector, labels, help well and input ownership, see [the System page](../settings/native-system-menu.md#native-pc-page-rendering-in-current-source). A [battle texture caption](battle-typography-source-boundaries.md) reaches the GPU through a different source.

## From widget list to draw

1. [draw_native_list](../../../native/at1_system_menu.cpp) admits the real widget-list owner, caller, extension, epoch, list records/strings, packet context, coordinates and fade. It constructs a 432×268 logical canvas. Source positions, plate geometry and glyph metrics are not window pixels. Keep the original `0x10694c` DMA flush/resume ahead of submission. No borrowed canvas pointer survives a yield. A refusal rejoins the original widget list; preparing a canvas alone is not a draw.
2. [Canvas and glyph stream](../../../native/at1_native_ui.hpp) carry white-ink logical quads and fade (0–128), **not** a full CPU RGBA bitmap of the PC page. Each quad retains an absolute X origin in 1/24 logical pixels through alignment and transport. Keep at least one logical pixel of advance; reset the pen on a new line. Rounding every glyph advance before adding it produces width drift. Do not compensate with a global X offset. The renderer quantizes on its destination grid.
3. [gpu::draw_native_ui](../../../upstream/runtime/runtime/src/gs/gpu/gpu.cpp) checks [target admission](../../../native/at1_native_ui_bridge.hpp) before touching the arena, caches or queue. Use context 0 from the original glyph packet (`PRIM=0x156`), not the previous primitive. Check CT32/CT24, pitch, scissor, XYOFFSET, write mask and no wrap. Textured/sprite tails additionally require compatible blend/depth state. The active HUD path has its own consumer. Otherwise flush preceding work, copy the owned payload, dispatch in order and mark the written pages. When recording a PC scene, the canvas and parameter record share the source payload; the scene owns the aspect projection. Do not pre-transform the System quads a second time.

## Font and coverage

On an unoverridden Japanese launch the page uses retail bank-0 characters, not the optional Russian face. On the Russian-opening/explicit-text route, [the Rodin provider](../../../native/at1_rodin_pc_font.hpp) can prepare the complete authenticated AT1LBL2 em24/4x family from `PS2_AT1_NATIVE_LABELS`; battle flags are not prerequisites. Preserve the logical 14px size and vertical bearings. Proportional advances trim fullwidth Cyrillic spacing, not ink. All 161 ASCII/Russian glyphs must prepare before publishing the provider. No per-letter font mixing. Missing/invalid package or missing face leaves the complete Windows M PLUS provider available; the explicit editable catalog also has an ASCII-only bitmap fallback. If no complete native draw is possible, keep the original widget route. Replace the catalog on a cold start, not halfway through a page.

The basic glyph is a 24×24 alpha4 tile; optional 96×96 immutable high tiles use the same inset/baseline/contour transform at four times the detail. A page uses one tile size throughout. It has at most 540 quads and a 700,000-word stream cap. Logical 16×16 spatial buckets keep quad order. Shared immutable tiles can deduplicate by ownership; sampled fingerprints alone cannot prove equality. Recheck content for collisions, keep the submitted bytes owned, and never reuse a cross-frame conclusion about a mutable address.

For high tiles with disjoint ink, direct source-cell integration can avoid an intermediate density-4 grid; overlaps retain max-union coverage. Raster densities 1, 2 and 4 describe sampling, **not** UI sizes. For dense RGBA captions the compatibility stream can omit entirely transparent logical blocks when `active × (1 + density²)` words beats `all × density²`; keep every texel of retained blocks. Output-area scene sampling can instead require dense source data. On the compute route, integrate fractional coverage with premultiplied color before signed `/128` blending; preserve CT24's high byte and CT32 alpha. Transparent input is not a request to clear the target.

## Verification

| Question | Narrowest check |
| --- | --- |
| Are advances, tile conversion and fit correct? | [Fixed-point pen](../../../tests/test_native_text_pen.py), [complete Rodin provider](../../../tests/test_rodin_pc_font.py), [ink bounds and dedup collisions](../../../tests/test_native_ui_ink_bounds.py). |
| Did a real page produce/submit the right geometry and preserve fallback? | [Page producer and submission](../../../tests/test_native_ui.py), [retail page lifecycle](../../../tests/test_native_system_page.py). A typed layer or recording sink is not a gameplay screenshot. |
| Does the production shader sample correctly? | [Offscreen runner](../../../tests/run_native_ui_linux.py): use `--work-dir` with an owned output directory, `--direct-high --red-control` for direct coverage, or the ordinary run for dense/sparse/low glyphs. Captured-caption/prompt inputs are separate from the synthetic negative controls. |

Check the actual PLAYER at the intended aspect/physical output and compare unresized crops before accepting a visual change. Offline readback does not establish frame pacing, physical scanout or full-game font coverage.
