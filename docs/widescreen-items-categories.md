# Source-scoped Items category strip composition

The category template `421260` has 35 records. Its frames, highlight strips,
icons, baked image labels and arrows now use the same centered UI X transform
as the Items list. Original image pixels, UVs, Y/Z coordinates, draw order,
selection logic and native timings are preserved. This is source packet
composition, **not** an independent high-resolution framebuffer or new artwork.

Shared textures are not globally reclassified. Type0 icons/left arrow require
the exact category descriptor and saved caller chain. Type11 ninepatches and
Type25 highlights require their original descriptor, family, and saved caller
through the original producer stack. The flipped right arrow has a separate
exact caller chain and descriptor; it supports both packed sprite and four-vertex
quad output, including the original rotation path. No global System arrow
whitelist is introduced.

## Complete producer generation

The new `category_panel_xyz` entry is emitted together with all three final
right-arrow seams by the widescreen instrumenter. Old generated `panel_xyz`
wrappers retain their former behavior rather than receiving half the category
change. Regenerate the complete instrumentation chain to use this feature.
The UI, name, texture-label and recipe validators authenticate the complete
known transformation and invert its exact insertions before original source
hash checks. They do not bless arbitrary newly generated hashes.

## Validation and limits

`test_category_widescreen_packets.py` executes pinned original CPU producers,
including functions crossing generated-unit boundaries. It checks all 35 source
records, both ninepatch paths, icons/labels, all eight highlights, the packed
arrow, differing-Z quad, and rotated quad with the original affine helpers.
Every packet word is compared, with the expected number of XYZ-only changes;
unrelated callers, inactive frames and movie/mixed composition remain unchanged.
Texture residency/state and renderer inputs are controlled in this fixture.
This is not a full game screenshot or GPU raster/clipping acceptance test.

The existing generic-list geometry/composition fixture and actual 48-row
cap/fill/cap packet witness fixture also pass. No game build or Steam Deck/FPS
measurement was run. `CXX`, `AT1_ELF` and `AT1_WIDE_GENERATED` select the local
compiler and canonical private retail inputs; no retail data is published.

Wide category mouse admission remains closed. The source category keyboard
and 4:3 mouse route are unchanged. Opening wide clicks requires a separate
actual emitted-geometry witness and immutable presentation ACK integration;
this rendering change must not be treated as permission to guess that hit map.
