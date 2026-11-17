# Battle command captions: preserve a common native font baseline

This is a local consistency correction for the ten optional native Russian
battle-command captions. It does not claim that the Japanese atlas's original
font baseline has been recovered from flattened texture pixels.

## The measured problem

The original atlas supplies a common 91x23 sprite family at the fixed panel
origin. Its visible geometry can be audited, but alpha bounds do not reveal a
formal font baseline. The authenticated native Rodin catalog does supply actual
glyph bearings. Previously `outline_a` rendered each word in its own tight
vertical envelope, then `battle_commands::prepare` cropped and vertically
centred it again. Words containing descenders consequently moved their baseline.

With the actual em24/4x catalog, the resulting baselines ranged from 63.33 to
69.67 dense pixels, a 1.58 logical-pixel spread. This was not a global GS offset.

## Narrow implementation

`outline_a` can now report the true baseline location in its output canvas:
its existing placement offset + 16-pixel ink padding minus the word's top glyph
bearing. All callers that omit this optional metadata retain their old behavior.
The command-family preparation passes this metric alongside the already prepared
canvas; it does not rerasterize the font or infer a baseline from visible ink.

Only this command family uses a fixed target of 69 dense pixels (17.25 logical).
That is close to the former position of the majority of captions and fits all
ten actual words with existing safety margins. It is a native layout choice,
not a claim that the Japanese font's baseline equals 17.25.

Placement is rounded to an integer dense-pixel translation, so source sampling
phase and every RGBA value remain unchanged. The true transformed bearings fall
within one third of a dense pixel of the target. No text is stretched or shifted
horizontally. Font outlines, colour gradients, italic shear, logical canvas size,
source UVs, original widget origin and input behavior are unchanged.

At the initial bearing-baseline checkpoint (before the separate command palette
profile removed the menu-title shadow), the dense-pixel Y shifts for captions
0..9 were:
`0, 0, +1, +6, 0, -1, 0, +1, -1, +3`.
All ten, including the descenders in the item/defence/wait captions, remain inside
x=4..359 and y=4..87 of the 364x92 raster. Invalid baseline metadata, missing runtime-provider metadata,
or a translation that would clip refuses before changing the output canvas.
The compatibility path without baseline metadata remains available for older
producers; runtime native battle commands use the checked-bearing path.

## Validation and limits

`test_battle_command_baseline.py` compiles the actual production provider and
runs synthetic ascender/descender glyph families under ASan/UBSan. It tests all
ten prepared captions, actual bearing consistency, exact Y-only pixel translation,
unchanged RGBA/X/scale and atomic fallback for invalid/out-of-range metadata.
The existing 270-case source-relative X-anchor regression remains intact.

Set both `AT1_ELF` and `AT1_LABELS` for the optional private-asset run. The runner
checks the pinned ELF and bounded catalog/CRC, then invokes the real catalog
loader, `outline_a`, and `prepare_battle_captions`. All ten actual catalog words
passed this path under ASan/UBSan. No game assets are needed for the synthetic
suite and none are distributed with this checkpoint.

A private atlas/canvas/frame reconstruction compares the original JP, previous
native and new native rows. It is not a captured live battle. A real frame still
needs to validate dynamic panel position, tint, background contrast and timing.
Other UI, names and locales are not shifted to compensate for this local issue.
