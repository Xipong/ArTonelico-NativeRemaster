# PR3 native HUD typography restoration

Restores main `a200f49` typography on PR3 `f5a7d40` without changing native-only
routing, startup configuration, game logic, authored translations or other text.

* `battle_glyphs::render_stat` reconstructs original HP/MP glyph material at 4x
  density inside the unchanged logical slots. Edge-directed reconstruction keeps
  source palette and limits integrated opacity drift to 2%; its conservative
  coverage reconstruction keeps exact source opacity mass. Both are native CPU
  raster preparation, not a legacy GS/emulation rendering fallback.
* `battle_names::render` integrates authenticated Rodin contours on a half-pixel
  coverage grid in the existing 4x Canvas. Retains editable names, family baseline,
  em14 metrics and source-neutral white/RGB50 material. No arbitrary new font.
* Name-only nearest descriptor sampling is restored by the companion material
  restoration in `at1_hd_gpu.inc`; HP/MP and other labels are not marked nearest.

Run `python tests/test_battle_name_style.py` and
`python tests/test_native_original_font.py`. These compile real production
headers under ASan/UBSan, preserving the existing palette/rim tests and checking
all names, edits, half-pixel coverage, original-glyph mass/palette, bounds and
atomic failure. No game assets, full runtime build or live acceptance are needed
or claimed by these focused tests. A live battle remains the visual acceptance
step. No flags/options or compatibility routes are introduced by this patch.
