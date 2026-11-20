# CT24 uploads into the native scene

PR17 bounded speculative CT24 mirrors to 32 operations per submit after a
Windows Vulkan run exhausted resources while mirroring hundreds of 16x16
tiles. The canonical GS upload remained correct, but exceeding the limit
invalidated the native scene copy. One full 640x448 image contains 1120 such
tiles; counting each as a separate bind group, compute pass and texture copy
made ordinary image updates unnecessarily expensive.

The renderer now collects the exact dirty rectangles of **one existing
disjoint upload dispatch**. `emit_pre()` sets the position after that dispatch,
then brackets its scene notifications with `scene_begin_uploads()` and
`scene_end_uploads()`. Each framebuffer generation is collected independently.
Horizontal runs are joined first, then vertical runs with identical horizontal
coverage. A complete tiled image therefore produces one mirror operation,
regardless of row-major or column-major input order.

## Ordering and pixel ownership

Every merge is an exact rectangle union. An L-shaped update remains two
rectangles, and separated patches never overwrite their intervening native
pixels. The existing CT24 destination, row, page, extent and framebuffer
rebasing checks still determine admission. Partial rows, wrapping, unknown
writes and depth aliases retain their existing refusal behavior. No batch
crosses a canonical dispatch or a draw, copy, readback or palette boundary.

At encoding, the original upload has completed in command order. Canvas mode
2 reads its RGB from the matching CT24 VRAM location and keeps alpha from the
native scene attachment. The pipeline receives the actual GS `SCALE` constant;
the original upload writes every sample, so the first sample carries the exact
uploaded RGB. The native view's dimensions and widescreen projection remain
independent of that storage multiplier.

The previous packed-payload mode remains the single-upload primitive used
outside a disjoint batch. It uses the same shader and attachment, not a second
renderer. The upload itself, game state, original resource data and frame
numbering are unchanged.

The 32-operation budget now applies **after** merging, across both current and
deferred scene buffers and all groups in a submit. More than 32 genuinely
separate regions still invalidate the affected native copy. Collection is
bounded to 8192 input rectangles per generation. If a later write invalidates
a generation before the group ends, its speculative mirrors are not allocated;
the other valid buffer can still be updated. Reset and submit clear pending
collection state.

## Verification

The sanitizer CPU test executes the production admission and batching code:

```sh
python tests/test_pc_scene_ct24_batch.py
python tests/test_pc_scene_sprite_owner.py
```

It passed 294 batching checks and the existing 91 scene ownership checks.
Coverage is compared against an independent per-cell mask, including random
overlapping rectangles, holes, both framebuffer bases, later invalidation,
separate command positions, allocation refusal and both collection/operation
limits.

The offscreen test executes the complete production `hwdraw.cpp`, upload
shader and canvas shader with synthetic inputs:

```sh
python tests/run_pc_scene_ct24_batch_wgpu.py --work-dir /path/to/fresh/qa
```

On WGPU Native 29.0.1.1 / Vulkan llvmpipe, all 30 cases passed 23,806,300
per-pixel comparisons with zero GPU validation errors. The cases cover GS
SCALE 1/2/3, native 640x448 and 1365x767, ordinary and widescreen projection,
both framebuffer banks, row/column tile order, holes, and packed-source versus
post-upload VRAM equality across swizzle pages. They verify 1120 input tiles
become one mirror and native destination alpha is preserved.

These are operation-count, pixel and ordering results on a software Vulkan
adapter. They do not measure game FPS, physical GPU memory pressure or confirm
the Windows campaign. The earlier live OOM and its original 32-operation fix
remain documented in [the route log](qa-ru-nemo-route.md).
