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

The encoder records active positions in a fixed 14,472-byte occupancy bitmap.
After the initial alpha scan, it visits only occupied source blocks to write the
stream; it does not rescan the entire dense image. Scratch use is independent of
source density, and no bitmap is retained after submission.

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

## Component measurements

`tests/benchmark_native_ui_stream.py` prepares a repeatable workload from the
bundled font files and runs the production C++ encoder compiled with GCC `-O2`.
The System workload uses the actual eight nonempty PC-page labels and positions,
production `line`/`paint`, and the Mplus font rasterized to the glyph ABI by
FreeType. This font boundary is not Windows GDI. The original measurement used a
density1 System producer; the [current producer](native-pc-page-density.md) uses
density2 at the same logical extent. The density2 row below measures that supported
transport; density4 remains a denser component case.

Observed on an AMD EPYC 9V74 shared host, with Pillow13.0.0/FreeType2.14.3:

| System extent | Density | Dense source bytes | Stream source bytes | Active pixels / all pixels | Encoder median |
| --- | ---: | ---: | ---: | ---: | ---: |
| 432 × 268 | 1 | 463,104 | 26,768 | 3,346 / 115,776 (2.89%) | 163 µs |
| 432 × 268 | 2 | 1,852,416 | 92,220 | 4,611 / 115,776 (3.98%) | 420 µs |
| 432 × 268 | 4 | 7,409,664 | 365,704 | 5,378 / 115,776 (4.65%) | 1,348 µs |

These medians cover the encoder's alpha scan, temporary stream allocation,
record construction and free, over 31 batches of 16 iterations after warmup.
They exclude font/layout/paint, existing target admission, arena upload, GPU
execution and presentation. Timings vary with host contention; payload sizes and
active-pixel counts are deterministic for the recorded input hashes. The former
two-full-scan implementation measured 377/840/2,458 µs for the same three inputs
in an earlier run on this host; this is component evidence, not a frame-rate result.

The production caption fixture's actual extent is 154 × 32, and its private
Rodin OTF is not bundled here. The benchmark therefore labels caption inputs as
**proxies**, using the bundled PT Serif Caption font and the title «Справка»:

| Caption proxy | Density | Dense source bytes | Stream source bytes | Active-pixel ratio | Encoder median |
| --- | ---: | ---: | ---: | ---: | ---: |
| Actual caption extent 154 × 32 | 1 | 19,712 | 10,976 | 27.84% | 10 µs |
| Actual caption extent 154 × 32 | 2 | 78,848 | 27,460 | 27.86% | 27 µs |
| Actual caption extent 154 × 32 | 4 | 315,392 | 95,676 | 28.55% | 79 µs |

The script additionally reports a 432 × 268 padded caption stress case. Neither
proxy is a capture of the production Rodin renderer. Repeat the component run:

```sh
python3 tests/benchmark_native_ui_stream.py --work-dir /tmp/at1-ui-stream-benchmark
```

The JSON report records exact input/source hashes, compiler command, per-case
payload and dispatch ratios, and minimum/median/maximum batch means. The added
stream correctness test is automatically collected by `tests/run_portable.py`
through the existing `test_native_ui.py` module; no test allowlist was expanded.
