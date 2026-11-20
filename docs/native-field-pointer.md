# Native field click-to-walk (opt-in validation)

On an exact SLPS-25604 desktop-source build, launch with
`AT1_FIELD_MOUSE=1`. Left click a nearby supported floor in ordinary field
exploration. A later click supersedes the previous goal. Right click or
manual controls cancel. Movement goes directly toward the goal and stops if
the original collision step can't make progress. It does not route around
obstacles, use mouse-to-stick emulation, relocate the actor, or change the
simulation clock. Without the flag the original path is unchanged.

## Source contract

- The original update caller `198F60 → 199014 → 1C0EB4` binds one ordinary
  exploration update to the fixed live actor `D0AD50` and current collision
  grid `D088A0`. Other callers of the same field routines, battle and menu or
  active dialogue/choice sources cannot inherit the goal. Map identity,
  skipped update, focus/viewport or render ownership loss revoke it.
- The paired original field draw returns at `198FE0`. It composes the field
  camera at `199758` with the same two original matrices used in the
  collision-geometry visualizer. At `15873C`, that visualizer multiplies
  world XYZW by the same column layout, divides by W, truncates GS XY to 12.4
  and uses original XY origins 1728/1824. A command uses its exact completed,
  submitted and acknowledged camera, not the newest live camera. Within the
  original camera aperture, native 16:9 reverses the host's Hor+ X transform.
- The grid is the original map's packed per-cell collision data. A bounded,
  read-only picker uses the original footprint, slope orientation and height
  rules. It refuses unknown, ambiguous, out-of-range or incompatible
  candidates. Opt-in scope is nearby category-zero floors inside the
  original aperture; native wide side bands are deliberately not clickable.
- At `1C1548` after original stick/D-pad handling, a validated native goal
  may contribute one bounded horizontal candidate to the original shadow
  position on the original update stack, plus facing/motion bits. Real
  controller input wins. The following original call to `1A3B4C` owns
  collision and committing position. The original Y, subsequent encounter,
  animation, timer and transition code remain on the original path.

## Verification and limits

`tests/test_native_field_pointer.py` exercises portable ground and target
lifetime cases. With local `AT1_ELF` and `AT1_GENERATED`, it also executes
the pinned original 1A69A8/1A6320 decoders, the original VU projection, and
the exact native setup down to the original sweep call (not full field
physics). Tests cover missed or ambiguous geometry, original feet vs
candidate position, stale/partial presents, competing native input,
retarget, blocked progress and same-map continuity. No game data ships in
this change.

Full live walkthroughs and production depth/overlay picking are not yet
verified. The collision grid is not a rendered depth buffer; an opaque prop
or nonmodal HUD image is not necessarily represented by it. Known modal
owners block input; no claim is made that clicks under every rendered
overlay or prop are rejected. This is ordinary field exploration only, not
a mouse route through map-selection, scripted transitions or every region.
