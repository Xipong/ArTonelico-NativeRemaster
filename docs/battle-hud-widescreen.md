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
| 11: 9-slice frame | `11fdd0` → `120cec`: `11fbf0` initializes argument byte `+35` to `1`, so the five non-corners go through `1158f0` → `114ccc` (XYZ stores `114e98`/`114f14`). Four corners go through `114a28` → `1147e8`. |
| 0: names, HP/MP labels, slash, bar backing | `114a28` → `1147e8`, X words at `1149ac`/`114a00` |
| 20: current/max HP/MP digits | Right-aligned `11b958` → `11a870` → `119a54` → `119a94`, X words at `11a110`/`11a1b0` |
| 42: live and damage bar fills | `124430` → `124484` → `10f6a4`, X words at `10f784`/`10f7bc` |

The alternate tiled path's endpoints are also guarded (`120590`/`1205c0`,
`1209c8`/`1209d0`, `120c90`/`120c98`), but that path is not the first battle's.
The stretched frame uses the existing exact AOT seams. Action rings,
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

The Windows build at `30bc29e` failed the matched visual gate (NCC 0.85024;
old left edge still present at right distance 532 px). The isolated replay
`at1-party-candidate-trace-39a20953d121459c94900ed350c026ee` retained all 635
frame-27998 GS primitives. Against the old wide trace, only the five non-corner
frame pieces on each card still had original wide coordinates: primitives
531–535, 552–556, and 573–577. The other 65 HUD primitives already had the
expected X transform. In particular, clipping did not explain the wide edge:
the compared pieces had the same full-viewport scissor in both traces.

The revised test uses frame-28000 status-list RAM and all 80 GS primitives.
For the 15 pieces that regressed, it executes the pinned generated type-11
preparation, initializer, branch and stretched sprite packet writer, with only
the resident texture selection stubbed. The original initializer must select
the stretch branch; a synthetic entry directly into a tiled loop cannot pass
this witness. The remaining pieces use retained endpoint replay against the
production guards. The test checks XYZ, unchanged stretched-sprite UVs, packet
counts, 4:3/inactive/movie gates, foreign callers, copied descriptors and a
mutated list. The `30bc29e` adapter fails the new test on its XYZ endpoints.

## Windows QHD result

Correct endpoints alone did not fix the artwork: the old nearest sampler snapped
to whole guest pixels after the horizontal contraction, dropping atlas columns
from digits and labels. The GPU now samples the authored columns of 3:4-contracted,
point-filtered atlas sprites at internal sample centers. This does not rewind the
camera, rescale the presented image, or change battle input. In the captured
frame 55 of the 80 status primitives qualify for this sampling rule; no primitive
outside the status group qualifies. `tests/test_battle_hud_texel_grid.py` checks
this against the original frame trace and exercises refusals without game data.

Windows build `c13ed11` completed the 28,002-frame route at 100% scale with no
failed presents. Sample raster: 2560×1792; final viewport: 2560×1440. On frame
27999, the two wide panel edges are **99 and 400 px** from the right (classic:
99 and 399; old wide: 132 and 532). Interior correlation with classic is
**0.97702** (old wide: 0.19454), passing the unchanged >0.9 threshold. This
is not pixel equality between aspect ratios; live MP and the scene behind the
HUD can differ. On a separate run of the same executable in 4:3 the *whole*
QHD drawables at 26000 and 27999 matched their pre-fix references pixel for pixel.
The accelerated capture is a geometry check, not an audio or frame-rate benchmark.

To repeat the visual check with three private replay archives, use
`python tests/measure_battle_status.py CLASSIC.zip OLD_WIDE.zip NEW_WIDE.zip`.
Each contains `27999.png` from the presented drawable, not a raw GS snapshot.
The `c1576d5` PLAYER archive (SHA-256 `b6606adafdf273ffb37fe37fda4de093634495bdea9108d309a2c6d4f80e8307`) was also exercised from a fresh relocated install at 16:9, using only its own launcher, EXE and game-data. The entire frame 27999 matched the accepted `c13ed11` wide capture (0 differing pixels; panel NCC 0.977015). On that same run a controller Confirm at frame 28200 wrote enemy ID 0 and committed count 1 via return `1d1584`. At frame 28500 the original battle allocation `1531d60` had turn 1 and enemy 0's base HP was 149955. These are read-only watch/exit observations, not a loaded state or a mouse-input test.
