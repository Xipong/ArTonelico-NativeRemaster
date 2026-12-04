# Native PC text rendering

Use this guide for the System PC page's glyphs, spacing, blurry text, missing draws or incorrect draw order. For the actual System selector, labels, help well and input ownership, see [the System page](../settings/native-system-menu.md#native-pc-page-rendering-in-current-source). A [battle texture caption](battle-typography-source-boundaries.md) reaches the GPU through a different source.

## From widget list to draw

1. [draw_native_list](../../../native/at1_system_menu.cpp) validates the real widget-list owner, caller, extension, epoch, list records/strings, source context, coordinates and fade. It constructs a 432×268 logical canvas and publishes it in the existing native draw order. Preceding chrome already belongs to that queue. An identified native page requires an available compositor and successful submission; a failed owned submission terminates the draw. Source positions, plate geometry and glyph metrics remain logical coordinates.
2. [Canvas and glyph instances](../../../native/at1_native_ui.hpp) carry immutable glyph tiles, positioned quads, explicit source paint and fade (0–128). Each quad retains an absolute X origin in 1/24 logical pixels. Keep at least one logical pixel of advance and reset the pen on a new line; the renderer quantizes on its destination grid.
3. The display or offscreen surface supplies its native color image, logical extent, clipping rectangle and alpha write policy to the [canvas renderer](../../../upstream/runtime/runtime/src/render/gpu/gpu.cpp). The canvas owns its ink, source-over blend and placement. The scene projects it into the fitted viewport and keeps the image alive until submission completes.

## Font and coverage

Japanese settings keep their retail bank-0 glyphs when a partial `pc-settings.lang` is loaded. A row edited into Cyrillic uses the PC face for the whole row. If the edit exceeds the slot, the original Japanese row is drawn. Russian-opening PC settings generate em19 glyphs from the authenticated Days One outlines supplied in `PS2_AT1_NATIVE_LABELS`. The PC provider prepares all 161 ASCII and Russian glyphs with one scale, a two-pixel left inset and a baseline at 19 in each 24px cell. Advances use the visible glyph width and a two-pixel gap. The PC provider publishes the complete glyph set after conversion succeeds. On Windows the bundled M PLUS provider remains available when the catalog is absent or invalid. Reloading the catalog requires a cold start. [PC glyph placement](../../../native/at1_pc_caption_font.hpp)

The entry, title, every setting label and value, action, and help line use the same logical 14px cell at either raster density. The selected plate, placement and preserved glyph bearings give the roles their emphasis. The source font's fractional pen positions the glyphs. Fitting and right alignment use the last visible sample across the run. Help wraps to two lines at the same size. The classic text-based hit edge uses that same visible extent and the wide hit area stays on the original plate. The source-authored ASCII widgets retain their compact layout and use the native font source.

This is the complete text suffix of **PC Settings**, not every menu in the campaign. The main field menu's fourteen labels, stock System's four text values, Items mode-0 target names and authenticated mode-3 inventory names share [one role-based native label layout](native-ui-text-consumer.md#native-menu-labels-and-items-target-names) and this canvas compositor. The numeric quantity beside an inventory name remains a separate native font draw. The menu label layout uses the bundled face, not the original bank or optional caption catalog. The original System's sprite labels/artwork and other generic text are not covered by that route.

The basic glyph is a 24×24 alpha4 tile; optional 96×96 immutable high tiles use the same inset/baseline/contour transform at four times the detail. A page uses one tile size throughout. It has at most 540 quads and a 700,000-word stream cap. Logical 16×16 spatial buckets keep quad order. Shared immutable tiles can deduplicate by ownership; sampled fingerprints alone cannot prove equality. Recheck content for collisions, keep the submitted bytes owned, and never reuse a cross-frame conclusion about a mutable address.

For high tiles with disjoint ink, direct source-cell integration can avoid an intermediate density-4 grid; overlaps retain max-union coverage. Raster densities 1, 2 and 4 describe sampling, **not** UI sizes. For dense RGBA captions the native canvas may encode only occupied logical blocks when `active × (1 + density²)` words beats `all × density²`; keep every texel of retained blocks. Output-area scene sampling can instead require dense source data. On the compute route, integrate fractional coverage with premultiplied color before signed `/128` blending; preserve CT24's high byte and CT32 alpha. Transparent input is not a request to clear the target.

## Verification

| Question | Narrowest check |
| --- | --- |
| Are advances, tile conversion and fit correct? | [Fixed-point pen](../../../tests/ui/test_native_text_pen.py), [exact PC tiles](../../../tests/ui/test_pc_caption_font.py), [ink bounds and dedup collisions](../../../tests/ui/test_native_ui_ink_bounds.py). |
| Did a real page publish the right geometry and preserve its source continuation? | [Page producer and submission](../../../tests/ui/test_native_ui.py), [retail page lifecycle](../../../tests/test_native_system_page.py). A typed layer or recording sink is not a gameplay screenshot. |
| Does the window shader sample correctly? | [Offscreen runner](../../../tests/run_window_ui_vulkan.py): use `--work-dir` with an owned output directory and `--backend vulkan`. The current window shader and native canvas encoder are compared against a source-cell oracle at several window sizes, including high DPI. It does not replay the former GS compute ABI or retail captions. |

Check the actual PLAYER at the intended aspect/physical output and compare unresized crops before accepting a visual change. Offline readback does not establish frame pacing, physical scanout or full-game font coverage.
