# Shared baseline for native battle names

The previous native name renderer centred each word's own ink bounding box.
That moved the font baseline when another character in the word had a descender
or accent. The same ascender therefore appeared at a different Y position in
names with different letter shapes. This was a name-local typography issue, not
a global screen offset or a change to HP/MP positioning.

The renderer now derives one vertical envelope from the original glyph bearings
of all eight names in the authenticated em24/4x Rodin family. Each name retains
those bearings against the same baseline, then uses the existing uniform 13/24
resampling, one-pixel outline and 64x18 canvas. Horizontal layout is unchanged.
The common envelope also gives the fill gradient one consistent vertical phase.
All names must have valid glyphs and fit; invalid/oversized families retain the
original rendering fallback. No shared dialogue font, packet origin, widget,
HP/MP sprite or game asset is modified.

Validation:
- Synthetic shared ascenders with one descender reproduce the old mismatch
  (RED) and share the same Y after the change (GREEN).
- ASan/UBSan: eight names, bounded ink/outline, malformed/missing family glyph,
  oversized envelope and unchanged output on refusal.
- Existing 156 isotropic-area/transpose cases still pass.
- Actual supplied authenticated Rodin contours rendered all eight names into
  their 256x72 dense canvases. Ink remained within x=8..247 and y=6..65 overall;
  the allowed clear margins are retained. Radolf remains the widest name.

This is CPU-rendered typography validation, not a live battle screenshot.
It does not prove 1:1 reconstruction of the original HP/MP font or fix every
reported label-position issue.
