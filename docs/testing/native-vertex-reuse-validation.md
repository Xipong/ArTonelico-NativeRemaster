# Native effect vertex residency

The production `EffectRenderer::prepare` now reuses an immutable GPU vertex
range when the complete compiled vertex stream is byte-identical. It still
compiles and validates the incoming authored group. Targets, materials,
scissors, pass order, depth policy and recording ownership remain local to
each preparation.

## Retention and miss policy

The cache has eight entries. Each retained compiler allocation has at most
64 KiB capacity, including unused capacity after clipping. This bounds its
CPU vertex storage to 512 KiB and the additional GPU buffers/pages it can
pin to 512 KiB. The existing current 64 KiB streaming page and live
recordings have their own ownership. Larger streams use the prior path.

A repeated most-recent stream needs one exact comparison. Other candidates
are filtered by a byte hash, then compared in full; a hash match never
establishes geometry identity. Misses move the already allocated compiler
vector into the cache without a second allocation or copy. Every recording
and cache entry retains its own WGPU buffer reference, so eviction and
renderer reset cannot release a buffer still used by recorded work.

After eight consecutive misses, the cache probes one in every 32 eligible
preparations. A hit restores normal probing. This limits overhead for
continuously changing geometry and allows a newly stationary stream to
resume reuse within 64 eligible preparations. This is a preparation count,
not a source-frame count.

## GPU regression

`tests/test_engine_vertex_reuse.py` builds `engine_vertex_reuse_wgpu.cpp`
against the actual renderer and pinned WGPU library, with assertions
explicitly enabled. The fixture wraps the real vertex buffer creation and
upload calls and reads back complete RGBA output through Vulkan.

Validated on Linux, GCC 14, WGPU Native 29.0.1.1 and Mesa llvmpipe:

- 300 repeated two-quad preparations produce one 480-byte vertex upload and
  one buffer allocation. The same test linked against main
  `1d14e52005ab5dca01cbc75725ea3b28665548a6` fails this assertion.
- Full-frame expected colors and foreground depth remain exact.
- Independent material revisions, alpha policy, scissors and render
  attachments can reuse vertices without reusing unrelated state.
- Position, depth, UV, tint and aperture changes cannot reuse stale bytes.
- Page rollover and eviction preserve older recordings and their pixels.
- Animated misses followed by a stable stream recover cache hits.
- Dedicated buffers above the small-recording threshold also reuse;
  streams or over-reserved compiler allocations above 64 KiB do not.
- Reset rejects recordings from the old renderer generation, and a fresh
  recording uploads and renders correctly.

The optimized fixture and its ASan/UBSan build passed. The existing effect
renderer regression still passes with 300 distinct small recordings using
two streaming pages. Its inputs are deliberately distinct so that it
continues to test page streaming after identical geometry gains reuse.

Run the GPU regression with a local pinned Linux SDK:

```sh
AT1_LINUX_WGPU_ROOT=/path/to/wgpu-sdk CXX=g++ \
  python -m pytest -q tests/test_engine_vertex_reuse.py \
  tests/test_effect_renderer_wgpu.py::test_effect_renderer_warmup
```

The SDK layout is `include/webgpu/{webgpu.h,wgpu.h}` and
`lib/libwgpu_native.so`. Select the intended Vulkan ICD through the usual
`VK_ICD_FILENAMES` environment variable if needed.

## Preparation benchmark

The same C++ executable accepts `--bench 1`, `--bench 16` and `--bench 128`.
Each case prepares 60,000 repeated groups and 60,000 changing groups, after
one warmup. Queue work is drained periodically. The changing case alters
the final quad on each preparation. This measures host renderer preparation
and real WGPU upload work; it does not measure in-game frame rate.

Main and the proposed implementation were built with the same harness and
compiler settings. Five alternating runs per size pinned the process to
one available CPU, with `LP_NUM_THREADS=1`. The table gives median render
thread CPU time in microseconds per group.

| Quads | Repeated, main | Repeated, reuse | Changing, main | Changing, reuse |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 2.203 | 0.585 | 2.209 | 2.224 |
| 16 | 4.289 | 2.204 | 4.527 | 4.590 |
| 128 | 23.560 | 14.984 | 20.205 | 21.990 |

After warmup, repeated cases issue zero vertex uploads or allocations.
Main issues 60,000 uploads: 14.4 MB, 230.4 MB and 1,843.2 MB for the three
sizes. Changing cases retain essentially the same upload work as main.

The shared machine was noisy, especially for the 128-quad case: changing
samples ranged from 19.03 to 60.60 microseconds on main and 20.16 to 25.67
with reuse. The measured changing medians were 0.7%, 1.4% and 8.8% higher;
these samples do not establish a stable worst-case overhead or a game
performance result. The adaptive miss policy is part of the implementation
because unconditional hashing and retention did regress continuously
changing streams in the initial experiment.

## Scope

This improves an active authored effect rendering path. It does not change
source-frame production, simulation speed, HUD timing, scene completeness
claims or intermediate-frame eligibility. Complete production scene
interpolation still requires an authenticated ordered stream covering every
scene writer and stable correspondence between source frames. A partial
model/effect suffix cannot supply that proof.
