# PC page: shared authenticated Rodin font

With an explicit valid AT1LBL2 `PS2_AT1_NATIVE_LABELS` catalog containing the
accepted em24/4x Rodin face, the PC page now uses that same font family as the
native battle captions. All 161 ASCII/Russian glyphs are prepared before the
provider is published. No per-character font substitution is performed.

Contours use the same em20 transform in the logical 24px tile ABI;
optional 96px tiles now preserve detail before target-resolution sampling
(see [high-density atlas](native-pc-high-atlas.md)). Logical PC text remains 14px. Vertical bearings and baseline are preserved.
The catalog's Japanese fullwidth Cyrillic advances are intentionally replaced
with proportional ink widths plus a fixed gap, without squeezing contours.
Page coordinates, original artwork, selectors and host settings transactions
remain unchanged. The GPU atlas uses a separately admitted high-density mode. Preparation requires no Windows GDI.

Catalog loading is independent of the battle name/command opt-in switches, so
visiting a battle first is unnecessary. Provenance, source binding, format and
CRC checks remain mandatory. No package, a V1 package, a missing em24 face or an
unusable glyph leaves the existing complete M PLUS provider in place on Windows;
if that provider is unavailable, the original game widgets remain the fallback.
The explicit catalog and prepared font are process-once: restart to change them.

This is the child PC page's font, not proof that the seventh System entry is
visible in a particular PLAYER build. The root entry still uses original game
font/packet consumers. Full game visibility remains a separate validation.
