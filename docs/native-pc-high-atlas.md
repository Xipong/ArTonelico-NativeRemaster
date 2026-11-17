# High-density PC text without metric changes

An authenticated em24/4x Rodin catalog now prepares optional immutable 96x96
alpha4 tiles for the **PC child page only**. Previously its detailed contours
were reduced to 24x24 tiles before being enlarged again on a QHD/UHD display.
The high tile applies exactly four times the old tile's inset, baseline and
contour transform. Original advances, 14px logical quads, line positions,
widescreen affine anchors and mouse regions are unchanged. Battle caption
producers and their fonts are not modified.

The complete 161-glyph family is prepared before its callback is published.
Missing/invalid catalogs or allocation failure retain the existing complete
platform-font provider. A high page cannot mix high and low glyphs. A renderer
or explicit old shader lacking the new transport refuses before mutation,
leaving the complete original child draw as its fallback.

## Ownership and bounds

Each shared immutable high tile occupies 4608 bytes. The 161 high tiles total
741888 bytes, plus the existing low tiles and small control blocks. Glyph copies
share that storage; the submitted stream owns copies of the deduplicated bytes,
never producer pointers. Repeated letters check immutable identity before full
content comparison. The existing limit remains 540 quads; the worst-case stream
is bounded below 700000 words (2.8 MB), less than the existing maximum dense
RGBA page. No full-page CPU RGBA raster is created in production.

Transport modes 4/5 are high plain/affine. Their header adds a side=96 word;
quad positions remain source logical pixels. GPU tile sampling and affine area
coverage use the high tiles. PC source sampling density becomes 4, not a new
font size or UI coordinate system. Modes 0..3 retain their existing layouts.

## Verification

- `test_rodin_pc_font.py`: source metrics and old low tiles unchanged; independent
  96px lattice probes, invalid input refusal, shared ownership, mixed-family
  refusal, deduplication and a 540-unique-glyph memory bound under ASan/UBSan.
- `run_native_ui_linux.py --high-density [--affine] --red-control`: production
  GPU readback, scales 1..6, densities 1/2/4, CT24/32 and scissor; a wrong source
  tile size is the negative control. Ordinary invocation checks old transports.
- `test_native_ui.py`: actual PC producer retains anchors/advances and selects
  density 4; actual submission owner rejects old shaders without mutation.
- The private-catalog scratch/DMA fixture verifies all 161 high glyphs are
  published by the actual authenticated catalog owner.

These are converter, transport, producer and offscreen rendering witnesses, not
full-game visual acceptance or an independent scene framebuffer. Catalog/font
assets and previews are private test inputs and are not included in the repo.
