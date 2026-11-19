# Shared native 2D coordinates

`native/at1_ui_coordinates.hpp` defines the native 640 × 448 logical domain.
The copied runtime header is used by current pointer consumers, native PC page
composition, source-bound widescreen HUD packets and the native canvas bridge.
Changing the fitted viewport, monitor resolution or DPI does not change a row's
logical position. No new full-screen scale or font replacement is introduced.

## Coordinate boundaries

| Boundary | Units and rule |
| --- | --- |
| Layout and hit testing | Logical 640 × 448, fractional positions retained |
| OS input | Coordinates in the same units as its fitted viewport |
| Host-to-game pointer transport | Half-open integer domain `[0, 65536)` on each axis |
| Original GS packet stores | 1/16 logical pixels plus the original XYOFFSET |
| Native PC glyph positions | 1/24 logical pixels, including alignment and advances |
| Native PC pointer rectangles | 1/96 logical pixels after the 3/4 affine; fixed16 for captured original controls |
| Raster bounds | Floor the first edge and ceil the last edge, once at the raster boundary |

`Viewport` and `Rect` are shared types. The EVD, main menu, battle, shop, recipe,
items, item category, confirmation and target consumers use the same viewport
validation and inverse map. Non-finite, zero, negative and collapsed viewports
are rejected. Bounds remain half open, so a click on a bottom/right edge cannot
select both adjacent rows. Existing frame, owner and viewport-revision checks
still decide whether a published layout is current.

The centered safe-area affine is `x' = 80 + 3x/4`; the battle HUD uses the same
scale around its established right anchor. The code names these two anchors
instead of giving each producer a separate expression. Widescreen eligibility
remains source-bound: this does not classify arbitrary sprites as HUD.
The inverse pointer viewport and emitted packet endpoints use the same affine.

## Fixed-point picking and drag edges

PC settings and dialogue compare normalized input directly against their actual
logical rectangles by integer cross multiplication. A rectangle with fractional
endpoints uses `ceil` for both normalized half-open endpoints: the integer
condition `n < right` is equivalent to `n < ceil(right)`. The old drag-region
conversion used `floor` for its last endpoint and discarded the final valid
sample when that endpoint was fractional. The shared conversion removes that
one-sample gap without enlarging the logical control.

The CPU fixture checks 720p, 1080p, 1440p, 2160p and odd-sized viewports at four
DPI scales, fractional logical positions, out-of-viewport events, centered/right
packet transforms and exhaustive normalized edge comparisons. It also compiles
the production consumers. These checks establish geometry, not the appearance
of battle names or every retail scene.

The native glyph stream carries exact `x24,y24` origins (1/24 logical pixels)
through its owned atlas records. Both density-grid and direct 96px coverage
renderers consume that same position; the scene-canvas consumer converts it to
floating point only at its raster boundary. A fractional trailing cell belongs
to its spatial bucket and cannot disappear through integer bounds truncation.
The current PC-page producer keeps those fractions when measuring a row,
centering an action or aligning a setting value against the existing right
inset. Its published pointer bounds use the same submitted glyph endpoints;
the wider plate hit areas keep their existing plate geometry. Original captured
controls retain their original fixed16 source bounds.

The offscreen Vulkan fixture includes fractional origins and rejects a deliberate
shader change that rounds them back to whole logical pixels. This exercises the
shipping shader at scales 1–6; it does not establish retail font appearance.
The admitted PC-page fixture uses current settings-model rows and checks exact
13/24-em advances, centered and right-aligned labels, and the resulting pointer
snapshot. It also verifies that an overflowing fractional glyph rejects the
whole line without publishing a partial label. No font family, row height or
combat-name offset is selected from a screenshot.

## Camera interpolation remains a separate scene-ownership change

This PR does not enable camera interpolation or claim extra animation poses.
The current presentation owner in `host/presentation.hpp` and `gs/gpu/gpu.cpp`
retains completed raster pictures. Repeating those at 120/240 Hz does not recover
world geometry or a camera.

The existing source-bound scene observation in `at1_scene_capture.hpp` covers the
actor wrapper `0x1b248c..0x1b24b0`. Its actor renderer `0x1b5034` temporarily changes
guest actor positions, writes render context `0xd01850`, and restores positions
after producing packets. Calling it from a presentation timer would therefore
not be a read-only camera render. Its captured context is not a proven camera
pose. Background draw coverage, slot 0, resource lifetimes and the complete
render context are still explicitly missing from that observation contract.

A live implementation needs an independently owned full-scene snapshot with a
camera position/orientation/projection and a discontinuity generation, and a
renderer that can draw it without advancing or mutating the EE simulation.
Only then can a previous/current pair be sampled at 60/120/240 Hz and reset at
teleports, camera cuts, scene changes and state loads. Adding a disconnected
pose interpolator or moving the final image would not supply those missing
production boundaries. The original simulation, battle timings and VM remain
unchanged by this coordinate refactor.
