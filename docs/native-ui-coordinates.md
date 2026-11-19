# Native window UI and original source coordinates

The outer `at1::ui_coordinates` domain is a **1080-high logical window**.
Its width is `1080 * drawable_width / drawable_height`: 1920 at 16:9 and 1440
at 4:3. Layout positions remain fractional and both axes use one uniform scale.
`DisplayMetrics` retains client and drawable dimensions separately, plus the
viewport revision; a DPI change therefore invalidates old geometry even when
one pair of dimensions happens to remain equal.

The original GS 640 × 448 domain is confined to `ui_coordinates::source`.
Those adapters describe original packets and controls. They are not the window
canvas and are not enlarged by replacing their constants globally.

The original party status HUD, field encounter meter and dialogue advance cue are connected through
the source-owned native layer described in [native-window-hud.md](native-window-hud.md).

## Window canvas and actual compositor

`native/at1_window_ui.hpp` is mirrored into the runtime include directory.
`window_ui::Canvas` carries one captured `CanvasSpace`, source `frame`,
`owner_epoch` and a layer kind. Its owned payload contains vector fills,
arbitrary-size glyph tiles and RGBA images. `GlyphQuad::tile_size` is the tile
side in logical units, not a font em; original 24- or optional 96-pixel atlas
coverage is sampled directly at the output pixel footprint. There is no
intermediate 14-pixel text bitmap or 640 × 448 window page.

The producer calls `window_ui::submit`; `gs.cpp` transports the complete canvas
to its render owner through the existing acknowledged native request queue.
`gpu::draw_window_ui` validates the captured dimensions/revision against the
current drawable, copies every glyph/image byte, and allocates a distinct
immutable GPU payload before admitting it. Finite bounds, payload size,
nonzero frame/owner, image dimensions and device storage limits are checked.
Admission failure publishes no replacement page.

The GPU submit path draws these payloads **after the game-image blit and before
the existing quick-menu overlay**, using a full-window viewport/scissor.
It works independently of whether the game image came from the GS fallback or
the native scene renderer. The new `window_ui.wgsl` vertex/fragment pipeline has
no game aspect, GS XYOFFSET or source framebuffer dimensions in its ABI.
Logical bounds remain floating point; only raster coverage expands to physical
pixel boundaries. Partial edge pixels retain their measured area coverage.

HUD and modal are separate complete layers. HUD is drawn first, then the modal,
independent of submission order. Images within a layer retain their
vector order; a producer that must interleave bars and artwork can represent
an untextured bar as a 1 × 1 RGBA image. The in-game PC settings page does not
submit a modal: its original chrome stays in the game picture.

## Source images and sampling

`ImageQuad::pixels` owns conventional straight-alpha RGBA8 (`0xAABBGGRR`,
alpha 0–255). `source_uv`, when present, describes the endpoints in texel
coordinates within that owned image. An omitted rectangle means the full image.
Decreasing endpoints mirror an axis. Equal, nonfinite or out-of-image endpoints
are refused. A source producer may crop an atlas first and translate its UVs
into the crop, without resampling the source pixels.

`ImageSampling::area` integrates source cells over each output pixel footprint.
`ImageSampling::nearest` preserves explicit source-centre/half-texel UV endpoints
and samples the selected original texel. It is the intended admitted-GS-art
mode. Color and alpha use ordinary source-over blending; this renderer does not
infer or emulate arbitrary GS ALPHA, TEST, depth or texture-environment state.
A HUD adapter must authenticate and validate those states before suppressing
an original draw. A complete candidate can be staged after each accepted
primitive so allocation failure keeps the preceding admitted layer and leaves
the current primitive on its original path.

## Exact picture and interaction ownership

A staged page belongs to one source frame. `Pictures::seal(frame)` consumes only
that frame's pending layer; the next source without a layer clears the preceding
page. Repeating a retained picture keeps its original page and token rather than
sampling future pending UI. Reset/load clears pending/shown layers and receipt
state. Immutable buffers can remain referenced by an encoded asynchronous job
after producer catalogs or CPU source bytes change.

Successful canvas submission is not evidence of display. The compositor emits
a `PresentTicket{frame, revision, owner_epoch, layer}` only for a layer actually
encoded against the current dimensions. The ticket travels with the async job
or the synchronous present. Native completion records it **before** publishing
the matching pointer presentation acknowledgement. A successful game blit with
a skipped native layer cannot certify native hit boxes. HUD tickets cannot
certify a modal with coincident numeric frame/owner fields. Display changes,
reset and a newly sealed source retire old receipts.

## Original source adapters

Existing dialogue, main-menu, battle, shop, recipe, item, category,
confirmation and target controls that are still captured from original packets
use the explicit source inverse map. Their original 640 × 448 geometry,
XYOFFSET and settled-state admission remain unchanged. Original packet stores
retain their original values; the native widescreen renderer owns projection.
The source affine `x' = 80 + 3*x/4` and right HUD anchor are display/pointer
adapter rules only, and do not apply to independent `WindowCanvas` positions.
PC settings use source-space rows in the original System interface. An
authenticated 4:3 fallback maps pointer coordinates through its actual fitted
area.

The source-native glyph path retains `x24,y24` origins through its owned atlas,
density-grid, direct 96-pixel and scene-canvas consumers. Original captured
controls use fixed16; legacy native-page records used fixed96 after their affine.
Those fixed-point encodings remain source contracts, not the modern window ABI.
Their normalized half-open bounds use ceil at both integer-normalized endpoints
so a valid fractional last sample is not discarded. Original text, effects and
combat-name placement have not been globally reauthored.

## Reproducible evidence

The CPU fixtures cover finite/invalid geometry, owned low/high glyph and image
bytes, UV mirrors/refusals, same-frame HUD/modal priority, source supersession,
repeats, reset, display/DPI changes and layer-specific completion receipts.
The production presentation fixture exercises synchronous and both asynchronous
submit modes; it preserves the real job/capture/completion functions while
controlling the raster/API boundary. Its negative control removes the queued
window ticket and must fail. It does not claim a real native-window present.

Run the actual shader tests with the pinned wgpu-native SDK and an explicitly
selected backend:

```sh
python tests/run_shader_startup_wgpu.py --work-dir <outside-repo>/window-startup --backend vulkan
python tests/run_window_ui_wgpu.py --work-dir <outside-repo>/window-readback --backend vulkan
```

The latter compiles the shipping C++ packet encoder and complete standalone
window shader, draws into both RGBA8 and BGRA8 targets, and reads the pixels back.
The independent reference starts with original source cells and logical bounds,
not the encoded GPU records. It checks vector edges, mixed 24/96 glyphs with
arbitrary tile sizes, translucent image coverage, cropped/mirrored UVs and
nearest source-centre sampling.

The software Vulkan acceptance covers **12 cases / 37,215,602 pixels**:
1280 × 720, 1920 × 1080, 2560 × 1440, 3840 × 2160, 1440 × 1080 and the odd
1921 × 1081 drawable, in both formats, including differing client/drawable DPI.
All pixels are within 2/255 per channel of the independently rounded source-over
reference. Three deliberate regressions are detected: source-640 × 448 mapping,
early rounding of logical bounds, and ignored source UVs. Shipping shader and
pipeline startup covers 26 cases including both new window surface formats.
Reports record source hashes and the actual adapter (Vulkan llvmpipe software).
This establishes connected geometry, coverage and packet/completion behavior;
live gameplay layout, original-HUD visual acceptance and hardware timing still
need the corresponding gameplay evidence. The old source-path checks are not
substitutes for this modern-window readback.

## Camera interpolation remains a separate scene-ownership change

This PR does not enable camera interpolation or claim extra animation poses.
The current presentation owner in `host/presentation.hpp` and `gs/gpu/gpu.cpp`
retains completed raster pictures. Repeating those at 120/240 Hz does not recover
world geometry or a camera. The native widescreen scene projects original
primitives without modifying source cameras, but does not retain independent
previous/current camera poses for interpolation.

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
