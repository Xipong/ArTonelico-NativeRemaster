# Native UI pixel streams

The native PC page and dense caption producers still publish their bounded
`at1::native_ui::Canvas`. The render owner now converts sparse canvases into
native pixel records before submitting GPU work. A record contains one logical
pixel index followed by that pixel's complete `density × density` RGBA source
block. No guest addresses, GS register packets or font-cache entries enter this
transport.

## What runs differently

`gpu::draw_native_ui` uses `make_pixel_stream` after the existing target
admission. A logical pixel whose entire source block has zero alpha needs no
record or compute invocation. Nonzero hidden RGB in such a block cannot change
source-over compositing. All source texels of every retained block are preserved,
including transparent texels needed by exact downsampling.

The payload is selected only when its word count is strictly below the original
dense payload. With `N` logical pixels, density `d`, and `A` active logical pixels:

| Path | Source words | Native compute invocations at renderer scale `s` |
| --- | ---: | ---: |
| Dense canvas | `N × d²` | `N × s²` |
| Pixel stream | `A × (1 + d²)` | `A × s²` |

These are exact transport sizes, not a gameplay benchmark. Both payloads retain
the existing arena guard word. A full 432 × 268 canvas at density4 has 7,409,664
source bytes before that guard; the stream avoids sending its transparent blocks.
Dense images remain on the existing path. The extra CPU compaction pass means
reduced transfer and shader work should not be interpreted as measured FPS gain.

An entirely transparent canvas is accepted without flushing preceding draws,
uploading data or invalidating texture caches. It performs no framebuffer write;
it never clears previously drawn pixels. Allocation failure while preparing a
stream refuses before any render mutation, preserving original draw fallback.

## Shader and ordering contract

The existing `native_ui` entry point accepts either transport. Parameter 13 is
the stream flag; parameter 14 is the active logical-pixel count. Parameters
0–12, pipeline indices, queue ordering and buffer bindings retain their existing
meaning. The shader resolves the record's logical position independently of its
source-block position.

Both paths use the same source sampling: exact/center sampling when renderer
scale is at least the source density, and integer premultiplied coverage when
reducing. Density4 → renderer scale3 remains covered. Clipping, signed `/128`
blending, CT32 alpha writes and CT24 high-byte preservation are unchanged.
There is one record per logical pixel, so separate invocations never race to
write the same destination sample.

The render owner still flushes preceding work before every nonempty native draw,
copies the payload into its own arena, and publishes the same framebuffer/cache
invalidations. It retains no pointer into the producer's canvas or guest memory.
No additional presentation acknowledgements or simulation ticks are introduced.

Explicit shader overrides predating `native_ui_stream_pixel` retain dense input.
Overrides lacking dense-source sampling retain their original scale1-only
admission. CPU, mirror and experimental hardware lanes keep original fallback.
This transport does not replace the remaining GS renderer or its framebuffer.

## Validation

The focused implementation checks completed with GCC address/undefined-behavior
sanitizers:

- 367,610 stream/oracle checks across source densities 1/2/4 and renderer scales
  1–6, including hidden RGB, low alpha, maximum extent and invalid late texels.
- 571 checks of the actual production `draw_native_ui`, arena, parameter and
  dispatch source slices: ownership, sparse records, no-op pages, custom shader
  fallback and cache publication.
- 98 geometry/target checks, including signed coordinate extremes. Coordinate
  admission now compares against bounds before addition, avoiding signed overflow.

The complete production `gs.wgsl` also ran in the offscreen C++ readback fixture
on Mesa llvmpipe OpenGL. All **720 cases** passed with zero API errors and zero
pixel mismatches: six renderer scales, three source densities, CT32/CT24,
clipped/unclipped patterns, and both dense and stream transports. Each case
compares the entire 32-KiB framebuffer at all renderer samples against an
independent CPU oracle. Deliberately broken source indexing, coverage reduction
and stream-position shaders produced expected pixel mismatches.

The Linux runner needs a C++20 compiler, an optional Python `wgpu` package and a
working Vulkan/OpenGL adapter. It reuses the same fixture as the Windows gate:

```sh
python3 tests/run_native_ui_linux.py --work-dir /tmp/at1-native-ui-check --red-control
```

The runner records input hashes, compiler output, adapter/backend and all
readback results in its work directory. `--backend vulkan` or `--backend opengl`
selects a specific backend. The existing Windows runner retains its Vulkan
default and now also covers the stream path. Linux software-adapter acceptance
does not establish Windows gameplay performance or complete game compatibility.
