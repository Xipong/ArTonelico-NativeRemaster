# Native widescreen rendering

The 16:9 view belongs to the native WGPU scene renderer. The original game
projection instructions and clipping constants execute unchanged. The AOT
instrumentation observes authenticated source activity and UI ownership; it
does not multiply camera registers, rewrite matrices, or compress XYZ packet
stores for widescreen.

## Current scope

This moves presentation of **submitted geometry** to a native wide viewport.
The native renderer also owns horizontal visibility at three authenticated
scene-actor sprite continuations; see [native actor visibility](native-actor-visibility.md).
It also admits an original eight-corner model bound in the wider viewport for
non-sorted types 0 and 5 and for sorted type 3 models joining an already open
batch with the same material. This requires a supported
render callback graph, stable control metadata and enough original packet
buffer capacity; see [native model visibility](native-model-visibility.md).
Other sorted model cases, Anime/Skin handlers and the documented additional
animation/effect paths retain their original early visibility decisions.
An object rejected before it produces geometry cannot be reconstructed from
the GS command stream. Full horizontal scene coverage therefore remains an
open migration requirement, and this change must not be presented as complete
native world rendering.

The original VU hardware coordinate guardband is preserved. Its shared camera
input already covers a larger horizontal range than the native 16:9 view; it
is not the original 640-pixel screen boundary. The experimental ADC recovery
observers, queue message and GPU entry point were removed after establishing
that source relationship. See [the retail VU source audit](native-vu-visibility.md).

Source investigation and the original-AOT tests use the exact retail `game-data/boot.elf`
(`SLPS-25604`, 9,974,324 bytes, SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`),
and its generated AOT source. Further coverage requires gameplay evidence.
The source observations and native visibility predicate retain
the exact ELF/instruction guards. Missing source bytes are not replaced with
guessed branch patches or a generic VU clipping override. The actor visibility
predicate leaves projection/packet data unchanged while allowing additional
original material and draw work for an admitted horizontal fringe.

## Projection and source ownership

The canonical GS raster remains 640 × 448 with the original 4:3 display
aspect. Its framebuffer pitch, VRAM writes, texture coordinates and emulated
registers retain their source meanings. The native scene target is allocated
at the fitted output size and rasterizes geometry at that resolution.

For a 16:9 target, the host vertex transform uses
`x_native = 0.75 * x_source + 80` in the 640-wide presentation domain.
This admits a source horizontal interval of approximately
`[-106.6667, 746.6667]`, preserving the original vertical field of view and
displayed object proportions. This transform is applied to host vertices
once; no source packet is rewritten and no completed 4:3 picture is stretched.
The existing 4:3 and 16:9 setting is retained; arbitrary ultrawide projection is
outside this change.

An original full-scene scissor expands to the native target. An explicit
partial scissor is transformed with its geometry. Eligible triangles and
sprites lying outside only the original GS scissor still reach the native
scene path, while the canonical GS raster continues to discard them.
Already-admitted lines and points receive native projection; wholly
GS-clipped discrete cells are not newly retained by this seam. Full-surface clears,
fades and admitted identity feedback cover the whole native target. Feedback
offsets and source-authored canvas placement use the same projection.

The old compressed-sprite texel-grid compensation is removed. Texture sampling
uses source-authored spans instead of trying to recognize CPU-squashed packets.

## UI and pointers

Original XYZ stores execute with their original operands. Adjacent observers
retain source identity, settled-state evidence and ownership without modifying
those operands. Existing UI layout helpers can calculate display geometry for
native consumers; their return values are not written back into source packets.

Source canvases also keep their original X and width in canonical VRAM,
including when the native scene later refuses the frame. The old canonical
glyph-affine shader modes are removed. `Canvas::wide_pc` remains temporarily
as ignored producer metadata; it has no admission, coordinate or sampling
effect. System no longer sets it, and native scene projection owns the affine.

Admitted HUD layers can use the independent full-window canvas described in
[native-ui-coordinates.md](native-ui-coordinates.md). PC settings stay inside
the game's original System interface. For System root controls, `bounds16` retains original
packet coordinates through size/inset validation. Publication derives separate
`bounds64` for hit testing:

| Aspect | Display X in 1/64 pixel | Display Y in 1/64 pixel |
|---|---|---|
| 4:3 | `4 * source_x16` | `4 * source_y16` |
| 16:9 | `3 * source_x16 + 5120` | `4 * source_y16` |

Repeated publication starts from the original bounds, so the affine is not
applied twice. Half-open pointer edges and meter drags retain fractional
precision.

## Movies, fallback and presentation

Frame-owned source observations distinguish scene/UI activity from movie
strips. Repeated movie frames remain 4:3 until a source frame carries evidence
that the movie has ended. A global accumulated camera-hook count cannot turn a
later movie into a wide scene.

Only a complete, admitted native scene fills the wide game viewport. If native
scene admission fails, the original GS picture is displayed at 4:3. The
renderer retains that actual viewport decision with the synchronous or
asynchronous picture and its presentation acknowledgement. Source pointer
surfaces are revoked when the displayed viewport does not match their captured
geometry. The PC settings child can use the classic fitted area instead when
the submitted source geometry was authenticated and the GPU completed a 4:3
fallback. An unproved source aspect never admits coordinate-based input.

## Verification boundary

The source-observation fixtures compare CPU state, the complete 32 MiB RAM and
scratchpad before and after the camera observations. The instrumentation
fixtures preserve original projection instructions and original XYZ stores,
including strict inverse/source validation. System geometry and presentation
fixtures exercise production consumers with synthetic source packets and
controlled presentation boundaries.

The authenticated retail AOT also exercises the original actor projector and
all three packet writers under ASan/UBSan. Their controlled caller and material
boundaries are documented with the actor fixture; they do not stand in for a
complete game session. The HUD endpoint at `0x1205C0` is an original conditional
branch delay-slot store. Its observer runs after that store on either branch,
while the branch condition is evaluated before the store exactly once.

Model fixtures execute the original transform, projector and both model
callers, keeping the complete model render function as an explicit controlled
boundary. A separate original camera/HiPClip/Shape/DMA fixture checks that
fringe coordinates survive the hardware guardband and produce the original
matrix and mesh packet references. The graph admission has independent
ordinary-input and refusal checks. These establish the documented bounded
contracts, not coverage of every resource graph in the game.

GPU checks must compile the complete shipping shader and exercise native
projection with pixel readback, including offscreen fringe geometry, explicit
scissors, source VRAM invariance, native canvas placement and full-surface
effects. Synthetic geometry checks establish those rendering contracts; they
do not establish full retail scene coverage or prove the missing pre-render
visibility migration. Retail gameplay and Windows PLAYER acceptance require
the corresponding original assets and executable build.

The asset-free production GPU fixture can be repeated with a C++20 compiler,
NumPy and the pinned wgpu-native 29.0.1.1 shared library:

```sh
python tests/run_native_widescreen_wgpu.py \
  --work-dir <outside-repo>/native-wide-readback \
  --wgpu-library <wgpu-sdk>/libwgpu_native.so
```

Its independent pixel oracle covers a 4:3 baseline, 1280 × 720 and 1600 × 900
wide targets, return to 4:3, fringe triangles, partial scissors, 256 authored
texels, identity feedback, dense/glyph canvases and a full-target fade. It also
compares all 4 MiB of canonical VRAM between aspect modes and rejects an
unknown/movie source stamp. The report records source hashes, the actual GPU
adapter, stable pixel counts and channel error. Software Vulkan is a valid
raster correctness check; it does not establish hardware performance.
