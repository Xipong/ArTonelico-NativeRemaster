# Battle party status at 16:9

At matched first-battle frame 27999 (2560×1440 client), two strong vertical
status-panel edges were 399 and 99 pixels from the fitted 4:3 viewport's right
edge, but 532 and 132 pixels from the 16:9 edge. The wide panel interior matched
the classic capture after right-anchored 3/4 compression (NCC 0.9837, versus
0.1945 without the transform). This was a geometry problem, not a different
HP/MP texture or text size.

The native producer in [`at1_battle_hud.hpp`](../native/at1_battle_hud.hpp)
corrects both final GS X endpoints with `right - 3/4 * (right - x)`, using the
640-wide source raster's right edge. The original 16:9 presentation then
preserves physical width and the distance from the right edge at equal viewport
heights. Y/Z, UV, color, guest registers, resource accounting, DMA, and input
are unchanged. Without a bound active non-movie widescreen frame, these hooks
are inert. The fix does not alter the final image or camera.

## Ownership in SLPS-25604

The battle draw return `1cf4a0` owns party HUD `2b9134`, which calls status card
`2b8bb4` (`2b9264`) and either HP list `4a2d78` or HP+MP list `4a2f28` through
`119060` (`2b8d70`). Each leaf walks the real saved return chain through the
list iterator and validates the complete selected list's original type/source
roster and terminator. Atlas 785 alone is not an owner (the trace has adjacent
unrelated draws on that atlas). The same guard and transform cover:

| Descriptor | Geometry consumer |
| --- | --- |
| 11: 9-slice frame | `11fdd0` and the retail non-power-of-two path; four corner calls into `1147e8`, and both endpoints in each of the three inline loops at `120590`/`1205c0`, `1209c8`/`1209d0`, `120c90`/`120c98` |
| 0: names, HP/MP labels, slash, bar backing | `114a28` → `1147e8`, X words at `1149ac`/`114a00` |
| 20: current/max HP/MP digits | Right-aligned `11b958` → `11a870` → `119a54` → `119a94`, X words at `11a110`/`11a1b0` |
| 42: live and damage bar fills | `124430` → `124484` → `10f6a4`, X words at `10f784`/`10f7bc` |

Four additional endpoint stores are authenticated by the widescreen AOT
instrumenter. The other stores reuse existing exact AOT seams. Action rings,
target data, and other callers of the shared sprite/number/fill leaves do not
qualify. Texture replacements inherit the transformed original packet geometry.
The optional native Rodin party-name canvas has no compatible affine mode for
textured captions; in wide mode its existing packet-geometry guard falls back
to the corrected sprite. No separate native HP/MP caption is added here.

## Headless evidence and remaining acceptance

`tests/test_battle_hud_widescreen.py` takes `AT1_ELF` (exact JP retail),
`AT1_WIDE_GENERATED` (text-stage AOT predecessor), `AT1_BATTLE_TRACE` (retained
`at1-battle-qhd-draw-*/kept/out/native.log`), and `AT1_BATTLE_STATE` (retained
`at-battle-mouse-live-*/kept/out/battle-reports.zip`). Run it with pytest under
`agent-storage run`; it needs an existing GCC with ASan and UBSan, or another
sanitizer-capable `CXX`. No capture or game input is recorded by this test.

The test uses actual frame-28000 status-list RAM, all 80 status primitives in
the independent frame-27998 GS trace, and exact compiled widened frame-loop
store expressions. Caller stacks are reconstructed from pinned retail
prologues; this is not execution of a loaded retail state or a complete GS
render. It checks all XYZ endpoints and positive ownership, 4:3 and inactive
frames, unrelated callers, byte-identical copied descriptors, one mutated row,
and the movie gate. The original action-ring and target-input tests still pass.
Windows rebuild and matched-frame visual acceptance remain separate: check
both right-edge distances and the interior, then use the ring and target
selection in the same session.
