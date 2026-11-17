# Battle command captions: fixed source-relative horizontal anchor

The native caption adapter used to tightly crop each styled word and centre it
again inside its 91x23 logical sprite. The original ten `AT_RING_MOJI` rows are
left-aligned, not independently centred. This caused word-dependent horizontal
displacements, rather than a single global offset that could safely be changed
for all UI text.

## Source evidence

For pinned JP ELF SHA-256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`:

- Ten descriptors at `0x49de30 + 20*i` have source U=0, V=23*i, end U=90,
  end V=23*i+22 and a 91x23 destination sprite.
- The original label widget at `0x4a39a8` uses this sprite family at panel-relative
  offset (+24,+1). This checkpoint does not change the widget or its position.
- The verified original extent `AT_RING_MOJI.tm2.lzr` has SHA-256
  `bd058fea049be468b9d5651b4ba62cb8868112b098f956516a264a10580b1a36`.
  It is a 128x256 T4/CLUT16 TIM2. All ten original cropped rows have visible
  outline pixels starting at U=0 at threshold alpha8/128.

The native output now has one fixed logical pixel of transparent safety on its
left edge. This is a source-relative alignment correction, not an exact recreation
of the JP outline. The original fallback still uses its unmodified original art.

## Unchanged properties

The ten current Russian caption strings, Rodin outline-A styling, colours,
2/3 isotropic reduction, 91x23 canvas, vertical positioning, UVs, guest selector,
source ownership guards and original-draw fallback are unchanged. No global
caption offset is introduced. Other locales/menus are not silently rerendered.
A missing/invalid or too-wide caption still refuses atomically rather than
being squeezed, clipped or partially published.

## Validation

A private exporter used the current production `outline_a` helper and
`battle_commands::prepare` with the existing verified em24/4x catalog.
All ten source and proposed canvases passed ASan/UBSan. Byte-for-byte comparison
confirmed only the expected integer X translation: every colour, alpha, contour
sample and Y coordinate is identical. Left shifts in logical pixels were:
18.5, 17.75, 13.25, 7.75, 24.25, 9.75, 0, 17.5, 13.75, 16.
The longest caption remains unchanged and fits x=4..358 of the 364-pixel raster.
All ten begin at x=4; no right clipping or vertical clipping was introduced.
A private sheet also compared all ten JP/original, current and proposed captions
on a reconstruction of the original three-slice command frame. This confirms
slot-relative layout only, not the dynamic position of that panel in battle.

`tests/test_battle_command_anchor.py` checks 270 synthetic cases under ASan/UBSan,
comparing every output pixel against the previous centring variant translated
without resampling. It covers all ten slots, fractional reduction extents, opaque
and partially transparent samples, maximum admitted width, excessive-width and
missing-caption fallback. Set `AT1_ELF` to audit the exact descriptor/widget
bindings against the local pinned ELF; no original ELF is included in tests.

Original atlas pixels, glyph bytes and any comparison sheets stay private.
This is not a live battle-frame acceptance or proof of identical typography.
Vertical baseline/style differences require separate evidence and are not
"fixed" by moving unrelated text.
