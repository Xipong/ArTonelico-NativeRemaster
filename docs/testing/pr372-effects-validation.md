# PR #372: effect integration and sampled model reuse

## Status and scope

This continuation combines the native effect ownership work from #379 with
sampled model image and prefix reuse. The final baseline is
`6c84c5f74d82a2128eb8eacb3cce1e524ed3f2a3`, which already includes #382 and
the #379 effect work. The validated production candidate is local
`d18fb917376a5b3e2084a44869a693cf3b96bcff`, published as
`22358240dd471a9a41274a7f84bfde8591fdc941` with the identical Git tree
`c3f127e406fc4891921b3ff441f63739fee23f23`. It preserves the concurrently
published RGB24 canvas-ink repair and its consecutive-clear regression
coverage (`1d47c84e`, `30238eb1`).

Final renderer checks, the fixed renderer comparison, the complete
controlled-publication retail pixel proof and both normal-cadence retail
pairs have completed. **Stable twofold whole-game performance is not
established.** Warm application Present improves 1.864× across the route
and 1.341× within the predeclared World segment. The held-prefix renderer
fixture improves 2.644×. Cold candidate shows only one World source after
long GPU stalls; its overall 2.688× Present ratio cannot establish a World
speedup. The separately labelled earlier
pilot compares `ec19a87d` with `0be44033`, not the current main. It does not
establish twofold whole-game performance or resolve the changing-opening
regression signal.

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

The final effect fixture passed with both `AT1_GPU_EFFECT_CAMERA=0` and `1`
after merging current main: 448 independently authored source-compiler cases per process,
plus actual GPU RGBA/D32 checks for motion, camera, fades, clipped endpoints,
image reuse, buffer sharing and retained lifetimes. Vulkan validation and
synchronization validation reported zero errors. The pixel-interlock route
was unavailable and explicitly skipped. A focused CPU gate also covers the
first publication without a curve, an empty channel pinned inside one output,
a later same-time output, first camera key pairs and retained readers after
an epoch/material cut. It keeps a constructed legacy zero-duration history
as a separate numerical control.

The final continuation also delays a camera effect's vertex page when its
first projection is completely outside the viewport. The full numerical
receipt remains available. A later visible output cannot reuse an empty
page; an already resident page remains valid while temporarily offscreen.
Two camera triangles upload zero initial vertex bytes, then 552 bytes at
their first visible output, and retain that page across subsequent changes.
Camera uniforms and all material/depth admission rules are unchanged.

The GPU reproducer fails the upload gate on the original code. Culling
without the visibility check fails the independent visible-pixel oracle.
The complete change passes repeated offscreen/visible transitions, one
ordered merged draw and delayed reads of old targets in both camera modes.
The earlier translation path already rejected empty bounds during admission;
this is not reported as a previously reproducible translation defect.

Model reuse now compares the observation pinned by one output execution.
Distinct source publications with identical sampled pose, camera and model
uniforms can reuse an image or a submitted prefix. UV producers retain their
ordering barrier; sampled skin palette owners remain alive through delayed
readers. Prefix selection checks both resident producers, preserves a valid
shorter fallback and stops an unsuccessful opening probe once no useful
resident candidate survives.

On the final `d18fb917` / published `22358240` tree,
`native-source-sprites`, `native-world-program-admission` and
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

The earlier integrated model build recompiled 37 of 40 translation units after the
effect owner headers changed. Only three objects with identical full
dependency hashes were reused. Its source inventory equals canonical
`painter_support_sources`; the matching Vulkan SDK receipt covers all 166
Rust/shader source files. This avoids combining old owner ABIs with new
headers.

The production fixtures are
[`native_effect_geometry_vulkan.cpp`](../../tests/rendering/effects/native_effect_geometry_vulkan.cpp),
[`native_world_program_admission.inc`](../../tests/rendering/materials/native_world_program_admission.inc)
and [`native_pc_materials_pixels.inc`](../../tests/rendering/materials/native_pc_materials_pixels.inc).

### CI findings and repairs

The GPU job on published `485c2bab` failed two real gates. Both failures are
retained in `ci-evidence/485-native-gpu.log`.

The source-sprite fixture still required every live World channel to reject
prefix reuse. That assertion contradicted the new pinned-input contract.
Its replacement checks the observable boundary: an unchanged live author
certifies identical physical inputs; a pose and tint publication at the same
timestamp cannot change an already pinned execution; a fresh execution sees
the update and rejects the previous prefix. Live UV sources still take the
ordinary ordered renderer. The test does not weaken the pixel oracle.

The Field failure exposed a production cache miss after geometry-history
churn. The bounded recent-history list contains insertion order, so a still
live parent can fall out of its four-entry shortcut. A changed suffix then
received a different prefix identity although every prefix byte still
matched. Preparation now compares the current parent first, followed by the
same bounded recent-history fallback. All exact topology, setup and wave
checks remain in place.

The existing GPU reproducer changed six intervening geometries. Before the
repair its independently recorded color/depth pixels were correct, but
prefix restore traffic was zero. After the repair the intended 20 by 18
patch restores all three four-byte planes, 4320 bytes, and every subsequent
bounded repair, cancellation and independent RGBA/R32/D32 comparison passes.
The combined assertion was split so a future pixel failure and a future
reuse failure are reported separately.

Published `22358240` passed all checks that ran: Repository hygiene, Windows
source compile, components, source-only acceptance, resource commands and
editor, native AOT, native GPU and native boundaries. The native workflow is
[48812205017](https://github.com/Xipong/ArTonelico-NativeRemaster/actions/runs/48812205017).
`ci-evidence/223-ci-status.json` and `223-native-gpu.log` retain the exact
head and job results. This is the configured PR validation scope; intentionally
skipped workflow jobs are not described as executed tests.

## Final renderer comparison: current main to final candidate

The unchanged common material fixture has SHA256
`52add620e1665dd60ccb106ba231706909e9ebe63dd1dd67871404821b031825`.
The measured interval includes publication, physical source submission,
visual recording, queue submission, attachment copies and completion. Three
rotating process orders yield 96 measured frames per side and scenario.
All 12 processes pass the independent final RGBA/D32 oracle. Initialization,
eight warmup frames and final readbacks are outside the interval on both sides.

Values are milliseconds per completed frame, median with p95 in parentheses.

| Scenario and clock | Main `6c84c5f7` | Candidate `d18fb917` / `22358240` |
|---|---:|---:|
| Held prefix, wall | 4.342 (12.572) | 1.643 (8.935) |
| Held prefix, process CPU | 10.145 (14.907) | 1.693 (6.152) |
| Repeating motion, wall | 5.180 (12.417) | 4.667 (14.081) |
| Repeating motion, process CPU | 11.831 (18.049) | 9.416 (13.680) |

The held-prefix median improves **2.644× wall and 5.992× process CPU**.
Wall p95 improves 1.407× and the wall mean improves 2.142×. The three
individual held wall-median ratios are 2.494×, 2.875× and 3.637×.
Draw calls fall from 16 to 1; the added
1,572,864 attachment-copy bytes are included in the measured interval.

Repeating motion has a 1.110× aggregate wall-median ratio and a 1.257× CPU
ratio; its means change from 6.356 to 5.222 ms wall and 11.666 to 8.141 ms
CPU. However, the per-process wall medians are 8.269/4.823/4.677 ms for main
and 4.038/3.957/8.045 ms for the candidate. The expensive regime changes
arms, and candidate wall p95 is worse. This does not establish a stable
motion speedup. No samples are filtered or attributed to a specific external
cause. One of four phases legitimately restores a previously submitted
prefix; the provisional second recording is abandoned. This is not a
never-repeating movement benchmark.

### Residual cost when no prefix can be reused

All 72 miss-phase samples per side remain in this analysis, including
outliers. They retain their frame numbers, phase and run membership.

| Clock and statistic | Main | Candidate | Change |
|---|---:|---:|---:|
| Wall median | 5.335 ms | 5.418 ms | +1.54% |
| Wall mean | 6.381 ms | 6.623 ms | +3.80% |
| Wall p95 | 11.816 ms | 14.510 ms | +22.79% |
| Process CPU median | 11.867 ms | 9.670 ms | -18.52% |
| Process CPU mean | 11.672 ms | 10.534 ms | -9.75% |
| Process CPU p95 | 18.049 ms | 13.948 ms | -22.72% |

The earlier aggregate 18% wall / 23% CPU slowdown is not reproduced by the
whole current-main sequence. Miss wall time still has a worse median, mean
and tail while process CPU is lower. This report does not claim that every
workload is faster or that timing variance identifies a specific regression.

### Earlier diagnostic pair, before the two CI repairs

Separate diagnostics on `8284793e` preserve the same acceptance fixture. Every
miss phase has identical measured GPU work: 16 draws, 192 vertex invocations,
147,456 fragment invocations, zero compute and zero image copies, with the
same World shaders. These counts do not prove equal internal driver costs.

In the second CPU diagnostic pair, recording-thread work is 0.455 to 0.531 ms,
about 76 microseconds more. Candidate publication allocates 128 control
blocks, 48 bytes each (6144 bytes total), in
`SceneWork::WorldInstancePool::acquire`. The large instances are already
recycled; each returned publication receives a fresh shared-ownership control
block. That bounded idle pool preserves last-reader lifetime and avoids the
older retained-backlog scan. Visual recording allocates 50/55 times versus
44, but allocates 63–66 KB rather than 146 KB. No unmeasured allocator
experiment is included in production.

The earlier `8284793e` comparison measured 3.059 to 1.088 ms held wall
median (2.811×) and 3.236 to 3.221 ms repeating-motion median. It remains
historical evidence, rather than a substitute for the final-source run.

Final evidence: `sampled-final-d18-current-main-ab/report.json`, SHA256
`014a7aed03a25ad1c6318bd16348ae58d37a32d88f25c9e358cf2673f4cd6b01`,
its `summary.json` and `miss-phase-analysis.json`, plus
`final-candidate-d18fb917/correctness-results.json` and
`final-d18fb917-preflight.json`. Earlier diagnostic evidence:
`sampled-final-current-main-ab/report.json`, SHA256
`be6e369288fd43195e32210c0f32075b61721f49f24b5b162c80b2f2045ae499`,
`sampled-final-cpu-diagnostic-v2` and `sampled-final-gpu-diagnostic`.

## Normal live cadence: current main to final candidate

The exact V4 binaries listed below first passed the complete controlled
pixel proof. The ordinary route then ran with real SDL audio, the normal
60 Hz source limiter, requested FIFO/120, no clock replay, no image or plane
captures, and no fixed publication horizon. Each branch has a fresh cold
cache; its warm cache is copied from its own successful cold run with
inventory hashes. Process order is cold main → candidate, then warm
candidate → main. The terminal observer keeps the ordinary scheduling
policy until all real source work and the last real Present finish.

These are one cold pair and one reverse-order warm pair on llvmpipe, not a
statistical demonstration of a stable factor or a hardware-GPU measurement.

| Metric | Main cold | Candidate cold | Main warm | Candidate warm |
|---|---:|---:|---:|---:|
| Complete process, seconds | 65.984 | 40.268 | 55.326 | 40.236 |
| Raw process CPU, seconds | 191.727 | 86.881 | 167.629 | 90.238 |
| Active process CPU, seconds | 188.414 | 83.364 | 164.721 | 87.638 |
| Sum of all retired GPU intervals, seconds | 57.917 | 30.977 | 45.245 | 27.118 |
| Application Present, Hz | 13.796 | 37.089 | 24.104 | 44.927 |
| Successful Presents | 863 | 1394 | 1275 | 1694 |
| Distinct shown source keys | 633 | 765 | 837 | 1005 |

The warm complete-process ratio is **1.375×**, active CPU **1.880×** and
application Present **1.864×**. The cold complete-process ratio is 1.639×,
active CPU 2.260× and application Present 2.688×. CPU counts driver workers
as well as game and renderer threads. GPU intervals are summed completed
queue measurements, not elapsed GPU wall time.

EE executes the same 2220 ticks in approximately 37.7–38.0 seconds in every
run. After EE completion, main still needs 25.800 seconds cold and 15.140
seconds warm to show the last source. Candidate shows it before EE completion
in cold and 0.002592 seconds afterward in warm. This is a reduction of
renderer backlog; the game's simulation clock has not been accelerated.

All four runs consume exactly 2220 real source seals, finish the full
mandatory work frontier, leave an empty queue, and show and acknowledge
source 2220 / epoch 1. The canonical ordered seal digest is
`a02f3dd8c88235ae927e904ecafea6610dd0f33f4e37112cce467a6d59db9b0c`.
GPU retirement and WSI acquisition/return accounting are complete. These
completion checks prevent a fast process exit from hiding unfinished work.

### World coverage and remaining stalls

The source ranges were fixed before the first live run: World/camera
1321–1719 and Karulu transition 1720–2220. Segment frequency uses actual
successful non-retired Present returns, `(N-1)/(last-first)`; it is undefined
when fewer than two outputs occur.

| Segment | Mode | Main Presents / distinct sources | Candidate Presents / distinct sources | Main → candidate Present Hz |
|---|---|---:|---:|---:|
| World | Cold | 95 / 95 | **1 / 1** | 9.375 → undefined |
| World | Warm | 94 / 94 | 92 / 82 | **9.891 → 13.264** |
| Karulu | Cold | 45 / 45 | 754 / 386 | 12.584 → 107.801 |
| Karulu | Warm | 56 / 56 | 715 / 385 | 14.088 → 87.045 |

Warm World Present improves **1.341×**. Cadence of first appearances of
distinct sources improves **1.194×**, 9.891 to 11.806 Hz. Among sources
actually shown, ready-to-first-Present latency falls from median **18.174
seconds to 0.200 seconds**, and p95 from 19.513 to 0.355 seconds. Distinct
source coverage is 94/399 versus 82/399. Omitted sources are not assigned a
zero latency, and more repeated source outputs are not counted as more
unique scene rasterizations.

Cold candidate shows only source 1578 within World. GPU submission 1048,
associated with source 883, lasts 3292.200 ms; the following submission 1049
on source 1578 lasts 1316.446 ms, after which source 1724 is shown. Source
883 was already 10.991 seconds behind source readiness at encoding start,
so the World coverage loss cannot be attributed solely to the later 3.292
second stall. Warm candidate also has a 967.615 ms interval at source 879
and a 316.249 ms interval at source 1250. A cold-cache-only explanation is
therefore insufficient.

The timestamp scopes include all commands, transfers and boundaries of
their submission, with acquire semaphore waiting before the first timestamp.
They do not identify an individual expensive shader or prove redundant
rasterization. One warm output with whole-scene image reuse still has a
212.704 ms interval. Main performs more source-only submissions, so comparing
only its visual submit against a candidate submit would omit real main work.
For warm World without whole-scene reuse, the median sum of all GPU intervals
since the previous Present is 71.022 ms for main and 49.869 ms for candidate;
p95 is 94.830 and 96.030 ms. Selected source/time differs, so these are
scheduling observations rather than an identical-input microbenchmark.

Warm Karulu includes 330 repeated source outputs and 520 whole-scene image
reuse outputs. Its high Present ratio does not establish the same factor
for unique rasterizations. **The 2× goal remains unmet across the game,
and cold World coverage remains a material limitation.**

Evidence: `retail-live-cold-pair-v2.json`, `retail-live-warm-pair-v2.json`,
`retail-live-segment-analysis-v1.json`, the predeclared
`retail-live-segment-analysis-plan.json`,
`retail-live-cold-world-diagnostic.json` and
`retail-submit-stall-analysis-v2.json`. The last report binds all four native
logs and reconciles every queue interval; SHA256
`5254ceb2b89243f038f56428b143a2e840280d7b09e3d0ca52af67715e805fbc`.

### Additional scene and GPU-pass diagnostic

One separate run uses the same accepted candidate V4 executable with the
existing `AT1_SCENE_TRACE=700:1800`, `AT1_VK_PASS_TIMING=1` and
`AT1_VK_PASS_INVOCATIONS=1` observers. It is explicitly diagnostic and carries
`performance_claim_allowed=false`. The ordinary source/audio/input and full
terminal-completion checks pass. No production source or binary changes for
this run; its extra queries change execution cost and scheduling, so its
timings do not replace the normal cold/warm observations.

Both scene lanes finish without drops. The GPU journal contains 140497
scopes across 973 measured submissions and 1657 lists, with no dropped,
skipped, pending or unavailable scopes. All 73948 shader scopes have
invocation counts. Parent render-pass and child graphics intervals overlap
and are never added together as independent costs.

The scene trace contains 928 physical `record`/`raster` pairs, all within
sources 700–866; none occur after 866 through 1800. Their repeated zero
picture/time/seed values do not prove execution of one identical scene:
the mutable source raster executor reuses those values for different ordered
primitive groups. The journal lacks full operation identities needed to
prove redundant source groups. The two long visual submissions on sources
882 and 1488 each contain one nonphysical record/raster pair and no physical
recording between adjacent Presents. They do not show repeated physical
World materialization.

The per-pass timestamps narrow the remaining delay. Source-only submission
569 lasts 3829 ms and contains a 3801.8 ms render-pass interval, while no
individual shader interval exceeds 1.351 ms. Visual source 882's submission
lasts 3182 ms; its longest World render-pass intervals are about 1177 ms,
while the largest corresponding World graphics interval is 2.443 ms. This
locates large unclassified gaps inside the outer pass boundaries. It does
not distinguish internal driver preparation, synchronization and execution
cost, and does not establish shader JIT as the cause.

All-submit inspection of the four original live logs also finds large
delays in main. Around source 470–477, cold main source-only submission 603
lasts 3407.983 ms; candidate source-only submission 651 lasts 3746.114 ms.
Before first field output, main cold submissions 997/998 take 1652.829 and
1523.988 ms, while candidate's comparable transition cost appears inside
visual source 883's 3292.200 ms submission. Warm main has a preceding native
826.562 ms interval and warm candidate has the visual 967.615 ms interval.
These brackets are not identical-input raster comparisons, but they show why
looking only at visual submissions incorrectly suggests a candidate-only
multi-second delay. No further production optimization is inferred from an
unattributed interval.

Evidence: `retail-current-candidate-scene-pass-diagnostic-v1`, its frozen
runner/observer receipts, `scene-presentation-correlation.json`,
`pass-submission-analysis.json` and `pr379-materialization-lifetime-audit.md`.

## Historical completed-frame pilot: ec19a87d to 0be44033

The tested local `0be44033` tree is published as
`f18e95a05d84d8714f263ca9cca0f73a6afe83d5`; both have Git tree
`4d7887021a9b38b9a9dbde96c9e8ee3e92d10150`.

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

## Retail build inputs before the final CI repairs

Both original PLAYER builds have 337 dependency-verified compilation units and
337 hashed objects. They use the same Clang 19.1.7 compiler, Release flags,
FreeType glyph backend, bundled fonts, SDL library and frozen QA observer.
Their Vulkan SDKs are separately source-matched: 156 source files for main,
166 for the candidate. The official native compilation pipeline ran for both
revisions. All 194 generated C++/binding outputs are byte-identical; each
receipt binds its own production source inventory.

| Build | Source | PLAYER SHA256 |
|---|---|---|
| Main | `6c84c5f7` | `58030c387312fc3b4d58cf0a99311d426ca67a7d528023ea550c00f9b2c0830a` |
| Candidate | `8284793e` / published `485c2bab` | `c8cb91c75018ebbb2fec193a7933e9b443d08061915b1d0e6ebc8daab725c37a` |

The single-file offscreen candidate update reran the official native compiler,
verified all generated output hashes and retained the mtimes of identical
inputs. Its dependency check admitted 336 unchanged objects and rebuilt
`visual_record.cpp` before relinking. Earlier binaries and receipts were
kept under their original identities rather than relabelled. After a later
disk-capacity failure, obsolete PLAYER executables/runtime archives were
removed with SHA256 inventories and preserved build recipes. All actual
dependencies and executables of the final V4 pair remain present and passed
the full closure check again. See `historical-player-output-cleanup.json`.

### V3 PLAYER pair and the missing QA journal

| Build | Production source | PLAYER SHA256 |
|---|---|---|
| Main v3 | `6c84c5f7` | `cbd1decd963b2023e9c4a66ff4c6842cb0d3d57c5478901f24a0e15325b86174` |
| Candidate d18 v3 | `d18fb917` / published `22358240` | `c8c47bc70c8c4d9c3fc0e6bb49c1f6c182064b5886ca1c75bfde3b7e741e8655` |

Both builds contain the same fixed-publication and terminal-completion QA
helpers. Their preparation receipts bind the before/after bytes of each of
the three affected observer owners. These flags remain separate and are
absent from ordinary production code.

The d18 candidate reran the official native compilation pipeline for
`d18fb917`; all 194 generated outputs remain byte-identical, and its 688-file
production source inventory matches that Git commit. The last continuation
rebuilt only `source_record.cpp`, retaining 336 objects after checking every
dependency byte. Earlier QA owners retain their actual original compilation
paths and hash-bound recipes; they are not relabelled as newly compiled
files. The build receipt SHA256 is
`148897a6948c3ad780e9e24565ca507c1dab811b3b5b8c45fba4bd95acc9d1c8`;
the full compile-closure SHA256 is
`05aef3c6d461e536f9a84ca39bbaea9de0ccdd2a2467c4409a768586911c19b6`.

The first controlled reference on main v3 exited successfully after all 1591
planned Presents, but emitted no publication-horizon journal. Its proof
therefore failed and remains failed. The observer had relied on a static
destructor, which the real windowed PLAYER's `std::_Exit` skips. The v4 QA
overlay adds an explicit, idempotent emitter after joined-owner shutdown and
`g_frame_log.finish()`, before `_Exit`, and flushes stderr. Admission,
publication, Present checks and journal fields are unchanged. Terminal
completion already has an explicit post-GPU-shutdown emitter and needs no
such change. This is a QA fix, not a production optimization.

### Final V4 PLAYER pair

| Build | PLAYER SHA256 | Build receipt SHA256 |
|---|---|---|
| Main `6c84c5f7` | `3e79847384435c61ae200c04488ceee5ef33144016fbd7dbc3ce4a91518460e2` | `d17d97b635c6298a300e060ca69e33fe05835a460d316f88c209671d4fa7a92a` |
| Candidate `d18fb917` / `22358240` | `713a945a84a70742bcd42aa3435cc6807a7b2b991b5c0091a9df985d8e7ce9e9` | `d9f78fa4fe86912ed8be04aaba2ac0dfcfd1e9b7e70945638ef129c0ac1e560d` |

Each V4 closure checks all 337 objects, retaining 334 and rebuilding the
three QA owners that include the changed helper. Production and official
generated outputs are unchanged. The final closures have SHA256
`583341c3f6bae29792e9c7b0cf2417a6733b0df5c7edff871ec800176078c951`
and `997faaf9d6906409c6d0eab796defa9daf76be8eb067f2916423c43453224f63`
for main and candidate. The actual-`_Exit` fixture verifies that two explicit
emissions produce exactly one complete journal; a missing emitter or an
unfinished emulation is rejected. All three lifecycle cases and the four
existing strict parser cases pass.

One subsequent candidate attempt exhausted the shared workspace while
writing capture files. Its first 1210 complete RGB records match the
reference, but the process and result records are truncated or empty; this
is a failed environmental attempt, not a partial acceptance. Original bytes
and a separately hashed `environment-failure-incident.json` are retained.
The successful retry used the same binary, inputs and complete reference/A/A
chain and executed all 1591 outputs again. Removing obsolete link outputs freed
1,003,210,682 bytes; both final binary hashes and every retained dependency
were revalidated before restarting.

## Retail controlled-publication correctness: PASS

The Viola → world map → Karulu route must use source-matched AOT binaries,
the same retail inputs/card and replayed source, input and audio decisions.
Timing acceptance requires a successful full-output proof tied to each exact
binary and seed, including output ordinals, PCM, physical planes and balanced
queue/WSI accounting. CPU and GPU observer modes are reported separately.
Requested presentation rate alone is not observed cadence. No retail timing
factor or twofold whole-game result follows from this correctness scenario.

The final route uses 2220 real source publications, a 640 by 360 client,
drawable and raster, widescreen, the normal 60 Hz source clock, a requested
FIFO/120 output cap and real 48 kHz stereo PCM16 SDL callbacks on the test
sink. Main and candidate both have source-matched AOT builds. The three
completed runs are:

| Run | Binary | Outcome | Checked outputs |
|---|---|---|---:|
| `retail-current-main-horizon-reference-v4` | Main V4 | Reference recorded | 1591 |
| `retail-current-main-horizon-aa-v4` | The identical main V4 | PASS | 1591 |
| `retail-current-candidate-horizon-proof-v4-retry1` | Candidate d18 V4 | PASS | 1591 |

Every output RGB hash and canonical publication-horizon row matches exactly,
with no excluded ordinals or pixel tolerance. The 148 chained EE checkpoints,
30 recorded pad changes, original image/audio/source/decoder decisions,
both checked PCM streams, final memory card and all four physical milestone
RGBA8/R32/D32 snapshots also match. Each run accounts for 1591 acquired and
1591 presented swapchain images, with none left unaccounted for. All real
source producer seals are recorded through source 2220 / epoch 1, whose
final planned output successfully presents. The separate live terminal
proof checks the full mandatory work frontier.

Common all-output SHA256:
`33d53ed931f83e7918874752cfad870c2102bed9787f2ca98b5644cf5cd86e15`.
Canonical horizon SHA256:
`d0477ca438cdf84b8266ea4d9d4e1989a310d4fbf0ce69ae76dc0ad302559d9b`.
Device PCM SHA256:
`ffed8618c2313d7a8503bbd65a951e299da3c9e94155fcedfa2414e79b006806`.
The device tape contains 16,683,008 bytes. These serialized, capture-enabled
runs deliberately carry `performance_claim_allowed=false`.

### Why image clocks alone were insufficient

The current-main seed and its first same-binary replay passed all 1591
drawables. The `8284793e` replay then differed at four output ordinals:
686, 688, 689 and 1147, corresponding to sources 951, 953, 954 and 1444.
Guest execution, input, card, PCM and all four physical milestone snapshots
still matched. A second identical-main replay also differed at ordinal 686.
These runs remain failed full-output comparisons; an A/A failure at one
ordinal does not explain away the other three candidate differences.

One missing replay input is the publication frontier. The same source token
and requested game time can observe different live owner history when the
producer advances concurrently. Later same-time executions are intentionally
allowed to see newly published keys. The first output must remain pinned,
but globally freezing all same-time outputs would change the game contract.

A targeted effect-only observer produced no effect journal. A later lifecycle
check established that the windowed PLAYER uses `std::_Exit`, bypassing its
static-destructor emitter. Therefore the absent journal says nothing about
whether those frames contained EffectGeometry, and it does not establish
which owner caused the differences. Its failed diagnostic census is retained.

### Controlled publication proof

The opt-in QA overlay `AT1_TEST_PUBLICATION_HORIZON=1` fixes the actual
published source token and epoch for every requested output. After sealing
and flushing the requested real source, the producer waits until its planned
outputs have successfully presented. The gate does not change game time,
authored coefficients, sampling arithmetic or the rendered numerical result.
It intentionally excludes later publications while each output is in flight.
It has bounded waits, cancellation checks and a buffered per-output journal.

This defines a new correctness scenario, not a cadence benchmark. The
original seed remains the oracle for image/audio clocks, guest execution,
input, card and physical planes. RGB uses a newly recorded current-main
reference under the same publication policy. That reference must first be
reproduced by the exact same main binary before testing the candidate. All
1591 RGB hashes and canonical publication journal rows must match without
tolerances or output exceptions. Build receipts bind the three observer
translation units, helper bytes, full dependency closure and exact binary.

### Normal cadence and terminal completion

A separate QA mode `AT1_QA_TERMINAL_DRAIN=1` leaves ordinary source catchup
running throughout the 2220-frame route. After EE execution ends, it keeps
the same FIFO and presentation policy until all real source work is consumed
and the final real displayable source has a successful, non-retired Present.
Only then may the normal GPU/WSI shutdown finish. The receipt checks the
ordered producer/consumer seal digest, exact work frontier and final source
identity; it does not require an identical count of optional visual samples.

This closes a measurement gap: EE completion or GPU retirement alone does
not prove that the renderer consumed the queued route. EE wall time, source
drain, final-scene Present and full teardown are reported separately. The
post-tail interval includes audio/card shutdown as well as GPU retirement;
it is not labelled as pure GPU time. The final source also requires its
matching application acknowledgement at the exact Present return time.
The terminal observer cannot be combined with image replay, captures or
the fixed-publication gate. Its exact binary must first pass the controlled
pixel proof. Present success is application-visible completion, not a claim
about physical monitor scanout.

The old `ec19a87d` seed and its replay passed, including all 1761 drawables.
The intermediate `0be44033` comparison remains a failed historical run:
three drawable hashes and the chained EE digest differ, while four route
images, four physical-plane snapshots, PCM and the memory card agree. The
older `ec19a87d` baseline used a different generated native program. The
intermediate candidate and current main have the same 194 generated outputs.
The historical comparison is not treated as a passing pixel comparison or
used for timing claims.

The fixed audio tape itself imposes a wall-time floor: the old seed contains
16,142,336 device PCM bytes, or 84.0747 seconds of 48 kHz stereo PCM16. A
fixed-tape replay measures equal work, not an unrestricted route completion
speedup. Live cadence requires a separate ordinary source/audio run without
visual replay or armed source-frame captures.
