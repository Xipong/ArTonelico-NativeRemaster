# Battle-name half-pixel coverage

Only the battle-name render style and its material sampling change. HP/MP's 4x original-glyph reconstruction,
command labels, menu titles, dialogue, localization strings and source ownership
checks are unchanged.

The authenticated Rodin em24/4x catalog remains the source. Its uniform em14
metrics, shared family baseline, tracking, white body and RGB50 7/4-pixel rim
are retained. Coverage is now integrated directly from the source glyph masks
onto a half-logical-pixel lattice. Each output pair uses an exact 24/7-source-
sample square footprint and is replicated into the existing 4x Canvas. No RGB
threshold, font substitution, per-letter hand edits, random dithering or global
sharpening is involved. This deliberately changes edge character, not the text
or font identity. It is not a reconstruction of the retail Cyrillic typeface.

Widths and heights round outward to complete half-pixel cells. The family shares
one vertical envelope as before; one name's ascender/descender never receives a
private baseline. Geometry can grow by at most one dense sample (1/4 logical
pixel) compared to the old ceil. The same 64x18 slot admission applies before
commit; oversized/invalid/unsupported text leaves the caller's output untouched.
Editable names use the same pipeline. There is no fixed-name bitmap shortcut.

The source-bound GPU name material must retain nearest sampling of this authored
lattice. Filtering it again erases this style. Other caption material filtering
is unchanged. The descriptor sets the preexisting nearest bit for name slots
only, on both native PC scene and compatibility paths.

Validation: `python tests/test_battle_name_style.py` runs the original palette,
rim, centering and atomic-fallback fixture plus 100 independently integrated
coverage cases, all eight names, editable names, shared baseline and invalid
input cases under ASan/UBSan. Private static comparison renders the actual C++
header against the authenticated legacy Rodin catalog and compares it to main
42002c2 and a legacy localized DDS. That DDS is only a visual reference, not proof
of the current retail TIM2 source. No asset or screenshot is included in this
source patch. Live battle acceptance is pending.
