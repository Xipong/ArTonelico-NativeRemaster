# PR #372: effect integration and sampled model reuse

## Status and scope

This continuation combines the native effect ownership work from #379 with
sampled model image and prefix reuse. The completed checks below bind the
integrated production tree at `0be44033` and the earlier baseline
`ec19a87d10bda4c4192d66a06d89f1c8a216d92c`.

`main` subsequently advanced to `6c84c5f7`; the updated candidate is
`072912eb`. **Correctness and performance acceptance for that new pair, and
the retail route results, are pending.** The pilot below is not a comparison
with the current `main`. It does not establish twofold whole-game performance
or resolve the changing-opening regression signal.

The host provides Mesa 25.0.7 llvmpipe with LLVM 19.1.7, not a hardware Vulkan
adapter. The pilot uses Clang 19.1.7, four llvmpipe workers and CPU affinity
0–4. The fixed renderer workload contains no game simulation or WSI.

## Changes and correctness evidence

The #379 integration keeps immutable effect geometry, exact interval key
pairs and compatible camera parameters resident. Integration checks exposed
and repaired three concrete defects: optional pipelines exceeded the saved
vertex-layout capacity; the first certified interval lost its key pair at
its endpoint; and a stationary member could prevent an otherwise compatible
moving effect group from sharing the sampled camera route.

The effect fixture passed with both `AT1_GPU_EFFECT_CAMERA=0` and `1` after
those repairs: 448 independently authored source-compiler cases per process,
plus actual GPU RGBA/D32 checks for motion, camera, fades, clipped endpoints,
image reuse, buffer sharing and retained lifetimes. Vulkan validation and
synchronization validation reported zero errors. The pixel-interlock route
was unavailable and explicitly skipped. These results precede the new
`main` change that omits an initial zero-duration effect leaf; that change
requires its own repeated gate.

Model reuse now compares the observation pinned by one output execution.
Distinct source publications with identical sampled pose, camera and model
uniforms can reuse an image or a submitted prefix. UV producers retain their
ordering barrier; sampled skin palette owners remain alive through delayed
readers. Prefix selection checks both resident producers, preserves a valid
shorter fallback and stops an unsuccessful opening probe once no useful
resident candidate survives.

On the integrated `0be44033` tree, both `native-world-program-admission` and
`visual-scene-reuse` passed with Vulkan validation and zero errors:

- CT24/CT32 equal publications hit; changed pose/program/camera rejects;
  delayed old/new/old images agree exactly.
- Animated model and skin prefixes pass in physical and visual recording;
  same-time live-channel publication and delayed pinned palettes pass.
- All five sampled-prefix cases reduce submitted vertices from 102 to 6,
  with exact RGBA8, raw R32 and float D32. The live-channel case remains one
  API draw because of batching, so call count alone is insufficient.
- Real submitted 17-model and 16-model captures exercise longer-prefix
  reuse, shorter fallback and an alternate changed opening.
- Mixed Screen/World prefixes, abandoned recordings, layout changes,
  independent output planes and camera sample times for 60/120/240 Hz pass.

The integrated model build recompiled 37 of 40 translation units after the
effect owner headers changed. Only three objects with identical full
dependency hashes were reused. Its source inventory equals canonical
`painter_support_sources`; the matching Vulkan SDK receipt covers all 166
Rust/shader source files. This avoids combining old owner ABIs with new
headers.

The production fixtures are
[`native_effect_geometry_vulkan.cpp`](../../tests/rendering/effects/native_effect_geometry_vulkan.cpp),
[`native_world_program_admission.inc`](../../tests/rendering/materials/native_world_program_admission.inc)
and [`native_pc_materials_pixels.inc`](../../tests/rendering/materials/native_pc_materials_pixels.inc).

## Pinned completed-frame pilot

Both binaries use the same frozen material fixture, SHA256
`52add620e1665dd60ccb106ba231706909e9ebe63dd1dd67871404821b031825`.
The two cases add a sampled identity author to the existing 128-layer
512×384 textured model workload. Each measured interval starts before source
publication and ends after the Vulkan completion fence. It includes physical
source submission, visual recording, queue submission and prefix copies.
Initialization, the first eight warmup frames and independent pixel readbacks
are outside the interval on both sides. A shader clip change at frame 24 and
restoration at frame 25 remain inside the held-prefix measurement.

Three rotated process orders provide 96 measured frames per side and case.
All 12 processes passed the independent final RGBA/D32 oracle. Values below
are milliseconds per completed frame, median with p95 in parentheses.

| Workload and clock | Baseline `ec19a87d` | Integrated `0be44033` |
|---|---:|---:|
| Held prefix, wall | 3.913 (4.358) | 0.943 (2.965) |
| Held prefix, process CPU | 12.027 (12.845) | 1.456 (3.378) |
| Changing opening, wall | 3.225 (4.216) | 3.803 (4.523) |
| Changing opening, process CPU | 8.710 (12.628) | 10.730 (12.991) |

The held-prefix median improves 4.15× wall and 8.26× process CPU; its wall
p95 improves only 1.47×. At the counter boundary, draws fall from 16 to 1 and
attachment copy traffic rises from zero to 1,572,864 bytes. Those restore
copies are included in the measured completion interval. Process CPU counts
driver workers as well as the recording thread.

The changing-opening medians are 17.9% slower wall and 23.2% higher CPU in
this pilot. Its means are lower, 3.472→3.026 ms wall and 9.687→8.599 ms CPU,
because the alpha pattern repeats every four frames and the deliberately
abandoned provisional second recording enables a valid recurring full-prefix
hit. The other three phases remain a miss-cost control. It is not a
never-repeating motion benchmark. Frame-eight draws remain 16 on both sides,
with no attachment copies.

Per-process miss costs occupy two regimes near 8 and 12 ms CPU. Both regimes
also occur in the baseline and in earlier candidates without #379; the
aggregate does not isolate a cause. A smaller miss-cost CPU difference remains
when comparable regimes are inspected. Further phase and actual-work
diagnostics are required before declaring the regression repaired.

Whole-child costs include shader initialization, warmup, readbacks and
teardown. For the held case their median is 2.004→1.942 seconds wall and
5.638→5.155 seconds CPU. They must not be presented as the warmed-frame ratio.

Evidence identifiers: `sampled-ab-integrated/report.json` SHA256
`88e45ad657946e61c00c0f838d1c6c17ca0a6bf90eb9b2ee578d107426b3ba24`,
`integrated-program-admission.log`, `integrated-visual-scene-reuse.log` and
their dependency manifests. Earlier standalone trials remain separate.

## Retail acceptance still pending

The Viola → world map → Karulu route must use source-matched AOT binaries,
the same retail inputs/card and replayed source, input and audio decisions.
Timing acceptance requires a successful full-output proof tied to each exact
binary and seed, including output ordinals, PCM, physical planes and balanced
queue/WSI accounting. CPU and GPU observer modes are reported separately.
Requested presentation rate alone is not observed cadence. No retail timing
factor or twofold whole-game result is claimed here.
