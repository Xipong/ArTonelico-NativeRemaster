# Editable menu headings: source-bound native captions

## Current contract

`tools/build_native_labels.py` compiles the existing `at1-texture-authoring-recipes-v1` records into `.at1labels`. `native/at1_texture_labels.cpp` authenticates the source widget and attaches a prepared canvas to its typed native screen draw. The source draw carries explicit material values, native image/palette identity and retained ownership. An admitted caption is mandatory; renderer failure cannot replay an older sprite implementation. A source without an admitted caption remains an ordinary native image draw.

The two admitted seams are kind 0 `0x118b58` and kind 1 `0x116690`. The source `0x116588` frame, animation/tint/fade, `0x118b90` continuation and `0x118fe4` epilogue retain their CPU owners. The shared native queue preserves order without the retired DMA flush/resume protocol. Navigation, input, save data and original CPU asset bytes remain with their existing owners.

### Glyph provider and preset

V2 owns its raster glyphs and needs no runtime `install_font()` callback.
The compiler requires the exact private `Ro-B.otf`, SHA-256
`0987c57944b505e7bc62b51efc2102942aacb9ec735a4276e86572a8c8be5ac7`;
a missing cmap, `.notdef` or different file is rejected. Rodin is the selected
Russian art direction, not an identification of the original Japanese font.
The OTF itself is not distributed by this documentation or the runtime.

Each admitted em from minimum through preferred has 161 glyphs: printable
ASCII 32–126 and the 66 Russian letters, including Ё/ё. The compiler records
FreeType bearings, 26.6 advances, ascent/descent and cropped alpha8 masks at
4× coverage; em 24 uses a 96px outline. V1 retains its explicit 24×24 alpha4
callback and `source_em` contract; install that provider before the first hook.

At load, the runtime prepares immutable glyph/layout/effect canvases. Each source draw authenticates its owner and copies the selected canvas with current tint/fade and explicit paint. Font layout, dilation and Gaussian filtering are not per-frame operations. Canvas coordinates remain logical source pixels; `raster_scale=4` supplies RGBA at four samples per axis to the shared compositor.

The explicit `native_preset: "rodin-outline-a"` has these parameters:

| Property | Value |
| --- | --- |
| Outline geometry | Original contours, run-global shear +0.20 |
| Ink spacing | Proportional ink plus 1 source pixel on each side; space 0.28 em |
| Fill | RGB `(106,119,145)` → `(48,62,102)` |
| Light rim | RGB `(212,219,242)`, disk radius 1 |
| Outer dark | RGB `(33,46,89)`, radius 1.25, alpha 64/255 |
| Shadow | RGB `(2,6,14)`, offset `(0,+0.5)`, Gaussian sigma 0.25, alpha 64/255 |
| Composition | Shadow → dark → rim → fill; straight RGB |

Convert alpha to the native 0–128 domain once after composition, then apply
source RGB/128 tint and fade. The C++ painter uses dense bicubic shear and a
bounded Gaussian kernel; it does not claim pixel identity with an offline
Pillow specimen or reconstruction of the original Japanese effects algorithm.

## Editing and compilation

The existing `ru` and explicit `render` fields remain the only translation
source. Identity `(asset.id, region.ja, region.rect)` is immutable. To restore
a full `ru` string, remove an authored abbreviated `render` explicitly. The
compiler does not shorten, wrap or rewrite canonical translation. The HTML
editor preserves native metadata; the initial preset is authored in JSON.

```json
{
  "ja": "ヘルプ", "ru": "Справка", "rect": [0,46,69,25],
  "native_preset": "rodin-outline-a",
  "native_layout": "shared-title-left",
  "font_size": 24, "minimum_font_size": 24,
  "padding": 0, "align": "center"
}
```

The preset accepts em/minimum 8–32, padding 0–16, alignment left/center/right
and one nonempty bounded ASCII/Russian line. Defaults are em 24/minimum 24
and padding 0. A smaller fit requires an explicit smaller minimum. Legacy
`stroke_width`, `fill_rgba`, `outline_rgba` and `letter_spacing` conflict with
this preset and are rejected. Asset scale and bitmap-font paths do not select
the runtime font. Unknown style, preset, layout or glyph refuses admission.

From the repository root, with explicit private inputs and a fresh output:

```sh
python tools/build_native_labels.py \
  --recipes /path/to/recipes.json --source-dir /path/to/source-textures \
  --elf /path/to/SLPS_256.04 --rpk /path/to/RPK.BIN \
  --font /path/to/Ro-B.otf \
  --output /path/to/new-output/menu.at1labels \
  --report /path/to/new-output/menu-labels.json
```

Without `--font`, compilation uses V1. The Python API keeps positional
`compile_labels(recipes, source_dir, elf, rpk, output, binding)` and optional
keyword-only `font=None`. V2 reports actual font identity/metrics, extent and
chosen fit or minimum overflow. Overflow is a bound row with original-sprite
fallback, never clipped text, squeezed outlines or silent abbreviation.

## Layout admission

`native_layout: "original"` uses the exact sprite box. The sole expanded V2
layout is `shared-title-left`: **154×32 at X=53, Y=19**, admitted only for the
original parent route:

1. `0x2bfa50` installs background `0x418170`, title `0x419760` at owner+100
   and secondary `0x426c90` at owner+200 with origin `(209,20)`.
2. `0x2bfb44` draws those owners. The title's centered anchor is `(130,19)`;
   the canvas ends at X=207 and stays above the next background region at Y=71.
3. Runtime requires widget `0x419760`, kind 1, unchanged template/terminator,
   zero parent origin, exact owner pointers/state/secondary origin and saved
   returns `0x1163f4 → 0x11907c → 0x11e4e8 → 0x11e430 → 0x2bfb88`.
   The update wrapper includes its 32-byte frame: relative to decoder SP,
   `0x11e430` is at +2304 and `0x2bfb88` at +2336; owner fields at
   +2224/+2288/+2320 must agree.
4. Exact ELF/AOT bodies and source spans generate `Binding.shared_title_layout`.
   A copy widget, another caller, kind 0, changed parent/secondary or source
   drift leaves the original draw responsible.

Long text alone grants no extra space. The compiler report and actual C++
consumer decide which authored rows fit; a result for one recipe set is not
a permanent list of supported translations or proof of every live parent.

## Catalog and source identity

`PS2_AT1_NATIVE_LABELS` is the optional UTF-8 catalog path, read through
`ps2::os::env/os::path` including the Windows wide environment. Empty/unset
keeps original Japanese sprites. A loaded catalog automatically admits its
valid `shared-title-left` rows; no second heading flag is required. Loading is
process-once/cold-boot, without hot reload. A nonempty opt-in gates the parent
before its first hook; successful loading sets `state_requires_cold_boot()`,
even when an individual row overflows. Japanese launch removes inherited opt-in.

| Wire version | Bounds and provider |
| --- | --- |
| `AT1LBL1\0` | At most 64 KiB; explicit external `install_font()` |
| `AT1LBL2\0` | At most 16 MiB; exact font SHA; scale 4; 1–25 sorted faces at em 8–32; 161 ordered glyphs per face; masks at most 192×192 |

V2 includes source/profile-bound header/count, metrics/alpha8, executable
preset/layout IDs, sprite/style/geometry, UTF-8 and footer CRC32. It has no
unused V1 colour/stroke slots. CRC detects corruption; it does not authorize
a file. Bounds, source/profile hashes, scalar order, nonempty glyphs, duplicate
rows, geometry, grammar, face presence, CRC and trailing bytes are checked.
Catalog, source/style and layout checks run before caption ownership. A source without an admitted caption uses its native image producer. An owned caption requires successful native submission; renderer refusal is fatal.

The binding is `config/game-bindings/slps-25604-texture-labels.json`, with ELF
SHA-256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
The compiler reconstructs the FP index, authenticates root/member/name/extent,
reads only the three required RPK extents and checks packed/decoded/private-TM2
hashes. The AOT prefix independently derives guards from the ELF. Runtime
checks the decoder, kind, CPU wrapper/continuation, type table, native image/palette identity and selected sprite. Equal palette, DDS key or dimensions are insufficient.

Registry rows `0x40f434/0x40f440/0x40f44c` (stride 12: ID/flags/path) bind
IDs 60/61/62 to root 2269 `fpack/status.fp`, members 6/7/8,
MENU_MOJI/MOJI2/MOJI3. The sprite table is `0x411c18`, stride 20. A recipe
rectangle may include transparent margins; it is not automatically sprite width.

| Index | Sprite VA | Member | Original | Sprite box |
| ---: | --- | ---: | --- | --- |
| 0 | 0x411c18 | 6 | メインメニュー | 140×24 |
| 1 | 0x411c2c | 6 | インストール | 120×24 |
| 2 | 0x411c40 | 6 | アイテム | 83×24 |
| 4 | 0x411c68 | 6 | 再結晶化 | 91×25 |
| 6 | 0x411c90 | 7 | セーブ | 66×25 |
| 8 | 0x411cb8 | 7 | カードコレクション | 154×24 |
| 9 | 0x411ccc | 7 | 隊列 | 50×25 |
| 10 | 0x411ce0 | 7 | システム | 84×25 |
| 11 | 0x411cf4 | 8 | 装備 | 46×25 |
| 12 | 0x411d08 | 8 | 詩魔法 | 68×25 |
| 19 | 0x411d94 | 8 | ヘルプ | 68×25 |

## Build boundary and verification

Edit `native/at1_texture_labels.{hpp,cpp}` directly; see the shared
[canonical source check](../build/native-only-pipeline.md#от-исходников-до-исполняемого-файла).
`tools/instrument_texture_label_units.py snapshot/apply` follows the audio
stage in `NATIVE_TRANSFORMS` and changes units 0005/0006. Source input is
read-only; output must be fresh and disjoint. Inventory, reapply, overlap and
drift guards remain mandatory.

For unit 0005, instrumentation inverts the exact current name/UI insertions,
checks the complete reviewed predecessor and requires an exact forward round
trip. Do not approve a new unit hash to bypass that composition. Unit 0006
retains its pinned pristine predecessor. Foreign body/suffix changes refuse.

Set `AT1_LABEL_GENERATED` to current pre-label AOT, `AT1_LABEL_SOURCE_DIR`,
`AT1_LABEL_RECIPES`, `AT1_LABEL_RPK` and `AT1_LABEL_FONT` to private inputs;
`AT1_ELF` may override the checkout ELF. Then run:

```sh
python tests/run_portable.py --suite test_native_texture_labels.py \
  --suite test_native_caption_font.py
```

These tests cover source decoder/kind/continuations, V1 and V2 glyph providers, tint/fade, copied widget and foreign caller rejection, Unicode paths, catalog bounds/CRC/grammar, cold boot and exact predecessor composition. [The direct caption fixture](../../tests/ui/test_native_caption_source.py) checks native canvas publication and explicit source paint; [the UI source fixture](../../tests/ui/test_native_ui_texture_source.py) checks final authored geometry. The font fixture can compare glyph-mask identity to `AT1_LABEL_ART_EVIDENCE`; CPU images are not game screenshots. Inspect `loaded/matched/submitted/refused/layout_refused/font_glyphs/prepared` to distinguish loading, fit and actual accepted draw.

## Open limitation

The binding contains eleven complete heading sprites. Split ダイブロード,
partial synthesis, English/omake siblings, names/status/config outside this
table and the Help illustration keep their original owners. Long full headings
need an independently proven parent layout or an explicit authored alternative;
there is no automatic shrink below minimum or truncation. Validate the actual
menu parent, fade, continued navigation and pixels in a Windows PLAYER.
