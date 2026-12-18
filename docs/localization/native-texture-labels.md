# Editable, source-bound native captions

[`menu-labels.json`](../../localization/ru-opening/menu-labels.json) holds UTF-8 menu titles and labels. The Japanese PS2 release supplies sprite bounds, material parameters and the original draw paths. The upright menu lettering follows the final North American release. The exact Japanese typeface has yet to be verified. The included [Days One](https://github.com/google/fonts/tree/main/ofl/daysone) is licensed under SIL OFL 1.1 and supplies Latin and Cyrillic caption glyphs, including Ё/ё. Title prompts use the game's existing bundled M PLUS Rounded 1c provider.

## Compile and use

From the project root, with the original Japanese retail ELF and RPK and fresh output paths:

```sh
python tools/build_native_labels.py \
  --recipes localization/ru-opening/menu-labels.json \
  --elf /path/to/SLPS_256.04 --rpk /path/to/RPK.BIN \
  --output /path/to/new-output/menu.at1labels \
  --report /path/to/new-output/menu-labels.json
```

Install the `AT1LBL3` catalog using `labels "menu.at1labels"` in a resource pack or `--native-labels-package FILE` when exporting PLAYER. Include `battle_text "battle.at1text"` or `--ru-battle-text FILE` to use the editable [battle captions](native-battle-captions.md). Pack selections apply at process start. PLAYER rasterizes glyphs directly from the original Days One TTF in the catalog. PLAYER archives include the font license under `licenses/Days-One-OFL.txt` and the rasterizer notice under `licenses/stb_truetype-LICENSE.txt`.

When assembling an existing Russian resource pack, pass `--texture-locale-source LOCALE --texture-locale-output NEW_LOCALE` to the same compiler invocation. It verifies and copies the remaining DDS into a fresh directory. It excludes every storage variant of the source sheets taken over by native captions. It also excludes `A7_RESULT2/3` when their member identity matches the verified Japanese retail build, where neither the texture registry nor the direct archive loader refers to them. Point `texture_locale` at that new directory if the filtered manifest contains DDS. The Russian campaign uses native text for all translated speaker bands and retains the illustrated title logo as DDS. It also retains localized `RESULT_MOJI1` and `RESULT_PARTS1` DDS: party names, recovery and the initial result/money labels have native owners, but other reward artwork still uses these sheets.

## Edit and fit

The recipe fields `ru` and optional `render` hold the canonical translation and any explicitly chosen short form. Removing `render` restores the full wording. Keep the existing source asset ID, Japanese text and coordinates. See [caption editor](editing-texture-labels.md) for the authoring workflow.

The `menu-gradient` preset uses upright glyphs and proportional ink spacing. The binding selects the paint measured from the Japanese sprite. Blue-gradient headings, white shop categories with violet rims, formation labels, system options and the save-slot notice each have their own foreground and edge. The compiler checks every line at 4× coverage with FreeType, and PLAYER checks the fit again using the rendered outlines. Headings can reduce ink width to 70% and step down to the authored minimum. The tightly sized shop categories keep one 13px size and allow greater horizontal compression. A line outside its box fails with the offending row.

The `original` layout follows the retail sprite box except for the six System option captions. Their shared 74 px lane ends before the selector; the localized hit region uses the prepared width. The menu's `shared-title-left` rail is 154×32 at (53, 19). Its field-menu secondary label begins at (209, 20). The picker uses the same translated name as the Parameter panel but prepares separate heading ink. Russian headings use 20 em, System row labels 14 em. The baseline uses the font's cap and descender rather than each word's visible height.

## Source and renderer

[`slps-25604-texture-labels.json`](../../config/game-bindings/slps-25604-texture-labels.json) binds the Japanese ELF registry and 20-byte sprite descriptors to authenticated FP members in the retail RPK. [The native UI plan](../../tools/native_ui_plan.py) attaches one compiled binding asset to the decoded caption and startup owners. [The label compiler](../../tools/build_native_labels.py) extracts the source records once; draw consumers and startup registration share those immutable values. `native/at1_texture_labels.cpp` admits the caption when the typed draw matches its source, descriptor and UV. Original tints, fades, animation and continuations stay with the original widget. Caption ink uses 4× coverage and alpha in the renderer's native 0–128 domain. System options and empty slots prepare a resident image with the catalog. Map labels prepare one image per caption on first use. These images keep the source sprite's geometry, tint, blending, alpha test, depth and clipping.

Save and Load use the same heading rail, but require the carousel's own draw return (`0x30bfe8`), live owner and matching mode. Their shared widget `0x419760` alone never authorizes expansion. Empty-slot lettering uses the projected strip under the authenticated carousel owner. The renderer remaps the strip's homogeneous texture coordinates to the resident localized image and retains its vertices, tint, fog and surviving triangles.

`AT1LBL3` records the ELF and profile SHA-256 values and the caption count, followed by the font length, unchanged TTF bytes, UTF-8 caption records and a trailing CRC32. The records carry sprite geometry, preset and layout. At cold boot PLAYER checks the complete TTF against its pinned SHA-256 before rasterizing it. Glyph coverage and individual caption surfaces are built in memory. The package carries no raster glyph bank. The bundled glyph reader and coverage rasterizer come from [stb_truetype 1.26](https://github.com/nothings/stb/blob/f0569113c93ad095470c54bf34a17b36646bbbb5/stb_truetype.h).

The PLAYER exporter accepts up to 512 KiB and ships the matching Days One license. Rebuild existing catalogs with the current compiler. When an admitted caption owns a draw, successful native submission is required. The retail image producer handles unselected or unrelated sprites, including Japanese mode.

## Verification

Set `AT1_ELF` and `AT1_LABEL_RPK` to the original Japanese source inputs and run the portable suites. Set `AT1_LABEL_GENERATED` to current pre-label AOT to exercise instrumentation against the generated bodies.

```sh
python tests/run_portable.py --suite test_native_texture_labels.py \
  --suite test_native_caption_font.py --suite test_native_caption_source.py
```

The compiler report lists the fitted source bounds, font size and ink width per row. The C++ checks cover glyph paint, authentic descriptors and parent guards, original-mode behavior, corruption and source drift. Their images show the native canvas before final Windows presentation. Use PLAYER to check navigation, fades and composited pixels on the live screen.
