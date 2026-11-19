# Original HUD in the native window

The original party status HUD, field encounter meter and dialogue advance cue have a connected
source-to-window rendering path. Their original draw owners still provide the
art, current values, animation and tint. Accepted pixels are composed in the
same 1080-high window domain as the native PC pages, after the game image and
before the modal PC page and host quick menu.

## Authenticated coverage

| Source owner | Native window content |
| --- | --- |
| Party status lists `4a2d78` / `4a2f28` | Nine-piece frames, names, HP/MP labels, current and maximum digits, slash, backing and animated bars |
| Field encounter draw `1cad24` / return `1cae58` | Original frame, backing and live fill |
| Dialogue advance descriptor `417990` / return `13e940` | All six original animation phases |
| Prepared caption on one of those same authenticated sprites | Existing tinted high-density translation pixels, including their own bounds and scissor |

The party gate checks the complete original list roster, each descriptor type,
the specific leaf/wrapper frames, and the parent status-card/party/battle draw
return chain. The encounter gate checks the three original descriptors and the
original field draw return. The dialogue cue checks its type-30 descriptor,
current phase and complete dialogue return chain. A shared atlas, screen position, or sprite shape
alone does not confer ownership. Burst, song graphics and battle command-ring
geometry are not admitted by these gates; their existing source paths remain
available until their complete owners can be verified.

## Source stores, real DMA and graphics ownership

`instrument_widescreen_units.py` appends witnesses after the existing pinned
XYZ stores and read-only geometry observations. The original stores remain
unchanged. The callback records the original XYZ and the value actually written
to scratchpad, and requires them to be equal. A legacy coordinate rewrite is
rejected. Coordinates, registers, cycle budget, texture data, packet accounting
and the original DMA call retain their original owners. These witnesses work
independently of the widescreen preference; native projection stays in the
renderer introduced by the preceding widescreen change.

`at1_hud_packets.hpp` binds each 64-bit endpoint lane to a scratchpad write
revision. A later identical overwrite invalidates the witness; a UV write in
the other half of the same quadword does not. The original DMA owner consumes
the bank metadata and copies it beside the original packet bytes in the
existing native GIF message. The EE, VU and render queues own their copies.
There are no guest pointers in the render claim.

Two endpoints must belong to the same source owner, frame, display snapshot and
generation. The GIF walker checks their exact byte offsets and actual XYZ
values. A new tag, PRE, or PACKED operation clears its incomplete pair. The
native scope exists only while the second original XYZ is consumed, or while
an authenticated caption replaces that exact sprite packet. Original GS
register writes and primitive-state retirement still run through their usual
owners.

Every envelope has a bounded, take-once token. Masked, fragmented, malformed,
reset and otherwise rejected transfers retire that token as well as successful
render consumption. Replaying bytes cannot revive an old native HUD claim.
These transient claims are not part of the save-state format.

## Material and draw-state adaptation

The existing HD consumer keeps a CPU shadow of uploaded texture bits and
latched CLUT slots even when no HD pack is selected. Original HUD snapshots use
that shadow; no framebuffer capture or GPU readback is introduced. GPU writes
invalidate the affected physical bitplanes before material admission. Reset
makes the source evidence unknown until it is re-established.

The same explicit DDS resolver selects replacements. A selected unavailable
replacement does not silently select a lower layer in the HUD adapter.
Existing native battle-caption materials require the same original image
content match and source-asset ownership as their established renderer.

The graphics gate admits the pinned flat FST sprites and untextured bars,
source-over blending, the original XYOFFSET, an unmasked nonwrapping CT32/24
target, and disabled depth writes. It rejects unsupported depth/alpha/scanline
operations, linear/mip sampling of original image materials, region repeat,
unknown texture bits and unsupported material environments. Disabled alpha
testing and an enabled ALWAYS test are equivalent admitted states for both
the original material and prepared-caption paths. TEX0 modulation/decal and
TCC are applied before raw GS alpha
(`128` means unity) is converted to conventional straight RGBA8.

Only the required texel rectangle and used latched palette entries must be
known. Unknown padding elsewhere in an original atlas does not prevent a HUD
sprite from being admitted. Original pixels and integer-scale DDS replacements
are decoded only for that rectangle. A fractional-scale DDS crop expands to
the nearest exact source/DDS grid; its returned source rectangle preserves the
original sampling density. The existing resolver's key/selection requirements
are unchanged. Atlas UVs and mirrored axes are explicit. The window pipeline
evaluates output coverage directly; it does not enlarge a HUD cutout from the
game framebuffer.

Original material tracking is separate from replacement planning. Keeping the
uploaded shadow for HUD does not allocate HD material tables for ordinary
scene batches when neither a replacement nor source tracing is enabled.

## Logical positions and texel centres

Authored 640-by-448 source geometry crosses one explicit adapter. The original
4:3 display extent maps to 1440-by-1080 logical units: source X uses `2.25`, Y
uses `1080/448`, and these HUD families are anchored to the right of the native
window. This retains the original display pixel aspect while the native canvas
uses square logical units. Width, window DPI and render resolution are not
mixed into the source packet values. Fractions are retained through clipping
and final window geometry.

The GS samples at integer source pixel locations. The window renderer samples
physical pixel centres. For each source axis the UV adapter subtracts
`0.5 * UV_span / original_XY_span`. This is exactly half a texel only for a
positive one-to-one sprite. The signed source slope also handles reflection,
fractional origins and scaled original geometry. The correction is verified
against production `shade_at` arithmetic, not estimated from a screenshot.

Prepared dense captions already include their tint and source coverage.
Their actual source bounds are mapped back through the authenticated
actual-to-original endpoint affine, then into the same native HUD coordinates.
Their original high-density pixels are retained and sampled over the output
pixel footprint.

## Admission, presentation and fallback

The render owner appends each image to an owned candidate for its source frame.
`draw_window_ui` allocates and admits the complete candidate before the original
GS primitive is suppressed. An unsuccessful append keeps the earlier accepted
candidate and leaves the current source draw available. This first version
prioritizes exact ownership and admission: it may upload successive complete
candidates while a HUD is being assembled, rather than using a mutable GPU
buffer shared with an in-flight present.

The existing window presenter seals only the matching frame, keeps HUD below
modal content, and clears an old HUD when a new source frame has none. Actual
presentation uses the window layer's own frame/revision/epoch/layer receipt.
`[native-hud] admitted=... fallback=...` reports draw admission counts, not a
claim that every admitted image reached the screen.

## Validation boundary

The repository includes source-owner and immutable-transport fixtures, real
Consumer/CLUT snapshots, modern geometry/material tests, a production GPU
consumer fixture, and native window GPU readbacks. The UV-specific Vulkan test
uses the complete production GS shader, redirecting only its final pixel-store
call to record interpolation results: 228,096 UV pairs across original scale 1
and HD scales 2/3/4/6 agree within 0.000021 texel.

The connected Vulkan test runs the production HUD adapter and Consumer through
the actual window admission, buffer creation, pipeline creation and encoding
functions. Three admitted draws (original sprite, bar, prepared dense caption)
and one renderer refusal preserve the preceding layer. Across the HUD frame
and the next frame without HUD, 4,147,200 readback pixels match within 1/255 per
channel, with zero out-of-tolerance pixels. This uses a real offscreen Vulkan
pass on llvmpipe; surface presentation and the source GS fallback raster are
outside this fixture.

```sh
python -m pytest -q tests/test_native_hud_source.py tests/test_native_hud_transport.py tests/test_hud_canvas.py tests/test_native_hud_gpu.py
AT1_HD_SANITIZE=1 python -m pytest -q tests/test_native_hd_snapshot.py
python tests/run_native_hud_window_wgpu.py --work-dir <outside-repo>/hud-window
python tests/run_hud_uv_probe_wgpu.py --work-dir <outside-repo>/hud-uv
```

The GPU runners require the pinned wgpu-native 29.0.1.1 SDK and a working Vulkan
adapter. [native-window-hud-validation.json](native-window-hud-validation.json)
records the measured scope, source hashes and final test results.

The source callbacks and native host/runtime/GPU also compile and link together
in the Linux validation build. That build has empty game registration; it is
not a retail PLAYER. The final build checked 110 canonical source bindings and
compiled/linked the host, runtime and GPU; all 611 observed production files
remained unchanged. Retail screenshots, Windows GPU performance, every
remaining original HUD family, and a full playthrough have not been qualified
by these synthetic checks.
