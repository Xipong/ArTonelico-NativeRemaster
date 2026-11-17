# PC text: eliminate accumulated fractional-width drift

The native PC page renders 24px font tiles at a 14px logical size. Its previous
`line()` implementation rounded **each advance** separately. For a font advance
of 6 this meant 4px instead of 3.5px, accumulating almost 30px of drift across
60 characters. It could also reject a row that actually fit the page, forcing
an unnecessary fallback. Other metrics accumulated error in either direction.

The production line owner now retains a 1/24-pixel pen and rounds only each
absolute glyph origin. Error stays below or equal to half a logical pixel,
independent of string length. The one-pixel minimum advance, original anchors,
14px tile size, y/baseline, font provider, 432px page boundary and atomic
missing-glyph/overflow fallback are unchanged. A new line starts with no residue.

This applies to the native PC settings page, not a claim that all original-game
HUD/dialogue layout has been corrected. Widescreen UI composition is a separate
transform and is not solved by a global offset or by this advance correction.

`python tests/test_native_text_pen.py` checks all 24 accepted advance metrics,
480 absolute positions, mixed-width rows, a formerly refused fitting 60-glyph
row, preserved anchors, line-reset behavior and unchanged atomic refusal.
