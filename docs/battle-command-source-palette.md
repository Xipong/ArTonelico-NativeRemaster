# Separate battle-command palette

The ten optional native battle commands previously reused the menu-title
outline-A gradient, tinted rim and dark shadow. The source AT_RING_MOJI artwork
has a different, consistent palette. This change isolates that distinction;
it does not recolour menu titles, battle character names, or the original atlas.

## Original evidence

The authenticated JP battle package's `AT_RING_MOJI.tm2.lzr` has SHA-256
`bd058fea049be468b9d5651b4ba62cb8868112b098f956516a264a10580b1a36`.
It decodes as linear T4/RGBA32, 128x256. The ten source descriptors select
91x23 crops at U=0 and V=23*i. Across **every** row, all pixels with GS alpha128
have RGB(81,81,120). Opaque-pixel counts in row order are
269, 272, 269, 314, 477, 543, 549, 289, 366, 212.
The principal white rim colour is RGB(255,255,255), GS alpha88; antialiased
transition entries have other colours and opacity values. These are pixel
measurements, not a claim that the original font/effect generation was recovered.

## Implementation

Only command preparation opts into an explicit palette argument on `outline_a`.
Its actual verified Rodin glyphs, run shear, spacing and isotropic 2/3 reduction
remain. The command body is flat RGB(81,81,120), with white radius-four dense-pixel
rim at opacity175/255, which rounds once to GS alpha88. The unrelated menu-title
gradient, dark rim and shadow are not carried into commands. Other callers retain
the previous default profile byte-for-byte.

The source-relative horizontal anchor and checked font-bearing baseline remain.
Removing the title shadow changes the ink envelope and therefore tight-crop
rounding; the final true baseline is still within one third of a dense pixel of
69, and all ten words retain the four-dense-pixel canvas safety margin. This is
not a promise of pixel-identical shapes or antialiasing to the Japanese font.
The complete command family must prepare successfully; otherwise original
rendering remains available. No guest layout, input, source UV or tint is changed.

## Validation

`tests/test_battle_command_palette.py` runs the actual provider with synthetic
ascending/descending glyphs under ASan/UBSan, with the optional authenticated
ELF/catalog path from `test_battle_command_baseline.py`. It checks all ten flat
bodies and translucent white rims, colour-domain invariants, unchanged default
menu selection, full-family missing-glyph refusal, and the existing exact
baseline/clipping tests. The source-relative X-anchor regression is retained.

A private comparison reconstructs the original frame with original JP, previous
native and new native captions. It is not a live battle or GPU/presentation test.
Original assets and comparison images remain private. A live frame is still
needed to assess dynamic tint/background contrast and animation in context.
