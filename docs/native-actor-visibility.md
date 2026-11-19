# Native visibility of scene actor sprites

The native 16:9 view now owns the horizontal visibility decision for the three
sprite arms reached by the original scene actor draw. It does not change the
camera, the source projector, its return register, GS coordinate operands, or
the 4:3 framebuffer scissor. This closes one specific rejection before GS
submission; it is not complete model/background/VU visibility migration.

## Source boundary

The authenticated Japanese retail projector at `0x128f2c..0x12903c` transforms
the component's two or four vertices with VU0 `vf20..vf23`, divides by W, and
writes original GS coordinates to the producer's stack. It rejects negative
converted W or coordinates outside the GS 16-bit range immediately. Completed
projection tests intersection with logical X `[0,640)` and Y `[0,448)` after
subtracting GS origin `(1728,1824)`.

Exactly three caller continuations in `0x127abc..0x1287d8` decide whether to skip
the component: `0x127e40` (two-vertex packed sprite), `0x128144`, and `0x1284f8`
(four-vertex arms). Their native control-flow predicate preserves the original
return register and only reconsiders a completed, exclusively horizontal
viewport rejection. Incomplete projection, W/range rejection, and the original
vertical intersection checks retain their original decisions.

The predicate uses immutable reads of completed projected vertices. Its exact
fixed-point mapping is `display_x64 = 3 * gs_x16 - 77824`, equivalent to
`x_native = .75 * x_source + 80`. There is no repeated projection or rounded
integer-width approximation. The original texture/material preparation and
packet writer then execute once, in their original component order.

## Ownership and effects

Admission requires the cold-boot ELF binding, an open source frame without a
movie marker, continuation and completed-loop witnesses, the scene caller
`0x1b5294`, render context `0xd01850`, and exactly one actor registry entry in
slots 1..29. VU projection columns must match that context and contain finite
values. Full original projector, producer, actor, wrapper and registry-loop
code spans are checked for live drift. Complete original generated-unit
SHA-256 pins are retained through forward and inverse instrumentation, battle
observers, and scene capture.

The predicate itself changes no CPU, RAM or scratchpad bytes. Letting an
additional render component continue deliberately adds its ordinary material
cache/upload, GIF allocation and draw work. It does not call a gameplay update,
advance animation or replay an actor draw. The actor record and original
projection/packet operands remain untouched. The original 4:3 scissor still
rejects the additional offscreen primitive in the canonical raster; the native
scene can retain it in its wider viewport.

Consequently, complete CPU/render-memory identity between actual 4:3 and 16:9
frames with different submitted materials is not promised. Texture uploads can
legitimately change canonical VRAM. The existing GPU VRAM-invariance test applies
to the same submitted source commands in both aspect modes, not to absent versus
newly admitted texture uploads.

## Verification

`tests/test_native_actor_visibility.py` requires exact `AT1_ELF` and raw
`AT1_GENERATED`. It extracts private original AOT into its temporary directory;
no original executable bytes or generated retail function bodies are committed.
The test runs the actual projector and all three actual packet-writing arms
under ASan/UBSan. Material residency is an explicit controlled call boundary,
not a claim that the complete texture cache or game was executed.

The fixture covers both fringes, all four mirror variants, one packet per
admitted component, unchanged source XYZ/UV/color/depth/header bytes, and exact
fractional native viewport boundaries. Disabled 4:3 and already-visible draws
retain complete original CPU/RAM/scratchpad results. Negative checks cover
vertical and W/range rejection, unfinished projection, foreign camera/caller,
unknown or duplicated actors, code and matrix drift, movies and sealed frames.
The production renderer's separate pixel-readback test covers retained sprite
and triangle fringes at its GS-to-native boundary.

Retail scene coverage, original material-cache behavior under added fringe
pressure, and Windows PLAYER acceptance still need gameplay validation.
Battle polygons, models, backgrounds, slot0, alternative actor effects and
VU-side rejection are not admitted by this actor-specific predicate.
