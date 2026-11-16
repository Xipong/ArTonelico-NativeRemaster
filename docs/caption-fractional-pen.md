# Fractional pen in compatibility native caption layout

The v1/preset-0 native texture-label path rounded each scaled font advance
before adding it to the next glyph origin. At em14, a 6/24 advance is 3.5 pixels:
20 narrow glyphs were positioned at 0,4,...,76 rather than 0,4,7,...,67.
This widened the ink bounds from 68 to 77 pixels and could unnecessarily choose
a smaller font or fall back to original rendering.

Accumulate the pen in 1/24-pixel units, round each absolute glyph origin once,
and reset the fractional residue on newlines. Existing per-label ink alignment,
padding, spacing, outline, integer advances, and failure behavior are preserved.
This is not a global offset and does not alter widget or GS packet positions.

`python tests/test_caption_fractional_pen.py` executes the actual layout function
with synthetic narrow glyphs under ASan/UBSan. It verifies fractional positions,
fit, newline reset, left/center/right alignment, integer advances, positive and
negative letter spacing, and missing-glyph refusal. The old implementation fails
the fractional-position assertion.

Scope: compatibility v1/preset-0 captions only. The authenticated Rodin v2
outline-A and supplementary battle-name/command renderers use separate paths
and are unchanged. No booted-game or live screenshot comparison is claimed;
this reproducer does not identify the cause of every reported shifted label.
