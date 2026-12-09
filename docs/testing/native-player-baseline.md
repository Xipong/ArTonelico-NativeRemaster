# Windows PLAYER baseline

Extract the baseline and candidate PLAYER. Record source SHA, executable
hash, driver and build receipt. Run the same installed game data, isolated
card copies, settings, language, texture pack, audio device and input tape.
For stock art set `--no-hd`, or select original textures in the manifest.
Start with field movement, dialogue advance, battle entry through one action
and exit, System → PC Settings → Back, and ordinary save/reload. Keep the
command, exit code and logs per run.

## Visual and source evidence

```powershell
New-Item -ItemType Directory -Path qa-visual/present
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-visual','--profile','desktop-qhd','--widescreen','1','--frames','8600','--scene-audit','8000,8500','--present-frame','8400','--present-dir','qa-visual/present'
```

Choose actual source ticks on the route. Read the scene audit with
`tools/summarize_pc_scene_audit.py --require-complete`. Match source tick,
fitted rectangle and final drawable. For an owner migration also check the
new native draw and confirm the retired raster is absent. Run the 4:3 control
separately. A missing drawable yields no captured PPM.

### Triage short visual regressions

Keep adjacent frames, triggering input, settings, build and source packs.
Locate the event in video, then sample neighboring EE/present sources. Compare
JP and RU with stock art before optional layers and use lossless pixel crops.

| Visible symptom | First evidence to collect |
| --- | --- |
| Entire battle map flashes or narrows | Match the fitted rectangle and ColorId to the presented source. Distinguish a missing source from an authored flash or wrong selection. See [scanout ownership](../rendering/presentation/native-target-resolution.md). |
| A floor, pipe, character layer or side area alone disappears | Check its authored geometry, material identity, and lifetime in the previous and next source. A full-width PC frame can still lack one layer. For arena layers see [the original writer boundary](../rendering/widescreen/native-scene-side-clip.md). |
| A splash shows a square, or one texture is unusually blurry | Compare decoded source color **and alpha**, the artist's intended edge, UV/atlas bounds and the effective sampler/blend in the actual draw. Check another consumer of the same material contract before changing it. |
| A label or speaker name jumps or changes face for a frame | Bind the affected rectangle to its actual title, name or dialogue owner. Correlate native draw and text commit with the presented source. See [native UI typography](../ui/typography/native-ui-text-consumer.md). |
| The encounter HUD blinks, doubles or jumps at battle entry | Match the source ID, window receipt and captured drawable over several adjacent sources. Check the frame and fill as one authored group. See [native window HUD](../rendering/widescreen/native-window-hud.md). |
| Portraits move to the sides while a dialogue box stays centered | Capture Shurelia and Lyner in `Event/1.evd`, dialogue 49 and 50. Check both sides at 16:9 and 125%, using the same presented source for the portraits, frame, name, ink and tail. See [portrait ownership](../rendering/widescreen/native-portrait-panel.md). |
| Camera is too close | Identify the exact scene and whether it is free field play or an authored cut. Compare JP framing; change the camera owner before projection, not the final image. Check picking, clipping and the next cut. |

## Whole-process cost of a scripted route

From WSL, copy each player's `build-receipt.json` beside its executable.

```bash
python tools/benchmark_player_cost.py \
  --before /path/to/base-player --before-sha "$BASE_SHA" \
  --after /path/to/candidate-player --after-sha "$CANDIDATE_SHA" \
  --game-data /path/to/game-data --qa-card-evidence /path/to/qa-card.zip \
  --frames 664 --press 375:start:8 --press 470:circle:8 --press 550:circle:8 \
  --present-frame 600 --present-frame 650 --output /path/to/new-results
```

The runner defaults to QHD/100% at cap 60. Use `--render-percent 125` for
3200×1800. It compares drawable RGB, then alternates three CPU/GPU pairs with
fresh process/profile. Samples require matching source frame and successful
Present sequences. `comparison.json` includes process wall/CPU and retired
Vulkan queue time. Default gate is 10× for the paired median CPU and GPU ratios.
Compare event-loop delays and focus changes separately from regular play.
[Historical retail handoff runs and exact EE windows](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/testing/retail-render-handoff.md).

### Matching the continuous renderer on Linux

Prepare retail AOT from matching inputs and install CMake, Ninja, Rust, SDL2
and Vulkan. Build each revision in its own worktree. Record a free-running
baseline, then replay identical source/epoch/game-time samples and the actual
SPU callback, tempo and decoder-availability schedule. The replay still
reads archives and decodes audio. The builder records SDK source, AOT,
compiler and executable hashes.

```sh
python tools/retail_workload/build.py --revision "$BASE_SHA" --generated "$BASE_GENERATED" --out run/base
python tools/retail_workload/build.py --revision "$CANDIDATE_SHA" --generated "$CANDIDATE_GENERATED" --out run/candidate
python tools/retail_workload/run.py --before run/base --after run/candidate \
    --game-data "$GAME_DATA" --out run/boot --frames 1000 \
    --press 375:start:8 --press 470:circle:8 --press 550:circle:8
```

Use a visible SDL window and stereo device on an idle host. Fresh processes
start with cold caches; `--warm-shader-cache` copies each revision's cache
from its proof run. Use `--software` and a matching ICD for a software control.
For a later scene give `--state`, matching `--card` and absolute last EE tick.
Production accepts state resume in classic view; cold boot uses widescreen.

Proof compares RGB and viewport hashes for each shown ordinal, controller
inputs, chained 15-tick EE checkpoints, source/device PCM and final memory
card. `--outputs` saves selected pixel files. Keep `display-hashes.jsonl`,
seed, receipts and logs. Include dedicated server CPU with `--x-server-pid`
and `--pulse-pid` (`xdpyinfo`, `pactl`), and serialize with `--lock`.
`--gpu-only --factor 2` gates 50% reduction in queue time. `--gpu-from-source`
selects work from the previous visual boundary through final retirement.
Capture, CPU and GPU measurements run separately.

### Guest checkpoints in input recordings

`ps2-inputs 1` retains CPU registers, scratchpad, guest clock and a rotating
RAM slice. Pending GPU-owned bytes keep their exact receipts. Hash order
follows VBlank; pad events precede their 15-frame checkpoint. Seekable files
replace a temporary end record when it resolves. Pipes drain before periodic
flush. Report and close resolve all samples. Write/flush/close failure
returns 2; replay stops on the first mismatching checkpoint.

## Timing in a separate run

Use normal pacing and audio. Repeat without image capture, readback or scene
audit. `windows_private_launch.ps1` requires `"allow_unpaced": true` only for
an explicit private `--no-limit` diagnosis.

```powershell
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-timing','--profile','desktop-qhd','--widescreen','1','--frames','8600','--frame-timing','qa-timing/frame-timing.txt'
```

Use `tools/compare_frame_timing.py --before BASE.txt --after CANDIDATE.txt --range 8000:8500 --output comparison.json`
for source refresh intervals. `--source-acks` checks delivery at the source
rate. For renderer intervals use `[window-stats]`, `AT1_VISUAL_TIMING=1`
and [visual timing](../rendering/presentation/presentation-timing.md).
Compare caps 60/70/117/170 and uncapped on the same route. Measure actual
Display Latency and FreeSync using Windows display events from PresentMon
and the monitor. Match input to the first image showing its result.

### EE-to-render handoff and freeze history

For a bounded handoff run set `AT1_RENDER_TAIL_TRACE=8000:8120` using
route-specific ticks. Keep `PS2_HITCH_LOG` and VU0 verification off.
Join `ee-present-enqueue`, `ee-render-flush`, `producer-backpressure`,
worker drain, fence, encode, acquire and Present by monotonic time.
`scene-source-copy`, `scene-destination-copy`, `scene-exact-z-copy` give
copy count/bytes; `scene-bind-groups`, `scene-texture-import` give creations
or misses/reuse. Use the maximum of `scene-texture-residency` bytes and its
actual capacity evictions, plus `scene-texture-revised` for source changes.

For longer runs use `AT1_HITCH_HISTORY_MS=40` (range 20–5000 ms) with
[opening input](../../tests/fixtures/opening-wave-inputs.txt) or the real QA
route. The journal captures up to 16 EE/source ACK gaps with 125 ms context
on both sides. Match open `end=0` spans to later completion by `span`.
`history_wrapped`, `omitted`, `windows_omitted`, `active_omitted` and
`collected_until` mark incomplete evidence. `menu-hold` identifies pause.
Use ETW for a hung process and WPR CPU stacks to distinguish application
and driver work. For audio compare PCM/cue, pause/resume, stop and reload.

### Radeon GPU Profiler

Enable `AT1_VK_GPU_PROFILE=1` for debug labels and resource names. Match its
hardware frame to output ID, sampled game time and submission using the
journal. Inspect `native resident world`, effects, copies, barriers and gaps.
Make a separate uninstrumented timing run. [Radeon Developer Panel](https://gpuopen.com/manuals/rdp_manual/).

## Component and diagnostic routes

Set `AT1_LINUX_VULKAN_ROOT` to the SDK from the checkout under test and use
an explicit ICD. Report private-input skips separately. For world/rendered
motion run `tests/run_qmap_apron_vulkan.py --world-motion-only` or
`--complete-motion-only`. Cover fractional time, source boundaries, cuts,
occlusion, animation and resource activation/retirement. Capture exact source
moments through `--present-frame` and test fractional motion separately.

| Boundary | Verification from the repository root |
|---|---|
| Authored immutable scene color, cache leases and vertices | `python -m pytest -q tests/rendering/textures/test_scene_texture_seal.py tests/rendering/materials/test_engine_vertex_reuse.py tests/rendering/textures/test_resident_texture_alias.py` |
| Effect vertices, material, surface compositing | `python -m pytest -q tests/rendering/effects/test_effect_renderer_vulkan.py tests/rendering/materials/test_engine_scene_material_vulkan.py tests/rendering/effects/test_surface_compositor_vulkan.py` |
| CPU recipe / geometry / direct HSE and original source | `python -m pytest -q tests/rendering/effects/test_effect_recipe.py tests/rendering/effects/test_effect_projection.py tests/rendering/effects/test_effect_hse_source.py tests/rendering/effects/test_effect_hse_geometry.py tests/rendering/effects/test_effect_projected_hse.py` |
| Resource lifetime, presentation receipts and capture | `python -m pytest -q tests/rendering/resources/test_native_resource_runtime.py tests/test_live_submission_depth_vulkan.py tests/rendering/presentation/test_present_capture.py` |
| HD resource residency and CPU eviction | `python -m pytest -q tests/test_native_hd.py tests/rendering/textures/test_resident_texture_alias.py` |
| Native build optimizations and blit | `python -m pytest -q tests/build_tools/test_build_optimization.py`; `python tests/run_native_blit_linux.py --out "$AGENT_OUT_DIR/native-blit"` |

`engine_vertex_reuse_vulkan --bench 1/16/128` measures preparation and upload
for repeated/changing streams. Its pixel guard redraws the first of 300
streams after the rest. [Scene capture](../rendering/scene/native-scene-capture.md).

### Render-tail counters and PSO trial

`AT1_RENDER_TAIL_TRACE=FIRST:LAST` permits up to 256 source frames. Include
preceding source ticks and keep dropped IDs visible. EE World waits of at
least 50 µs appear in the trace. Match `oldest-fence-index` to `submission-index`
by both fields. `AT1_VULKAN_CPU_TRACE_FRAMES` adds CPU timings for submit.

| Event | Field a | Field b |
|---|---|---|
| `scene-render-passes` | render passes | draw operations |
| `scene-world-render-passes` | resident World render passes | World paint operations |
| `scene-world-material-direct-draws` | native material direct draws | destination effect direct draws |
| `scene-world-effect-copy` | ordered effect snapshot copies | bytes |
| `scene-world-depth-snapshot` | World exact-Z copy commands | World requests covered by an existing exact snapshot |
| `scene-native-pipeline-miss` | native blend/coverage/depth PSO key | success |
| `scene-depth-export` | pure D32 export (1) or preserve-high-bits export (0) | pixels |
| `scene-pipeline-validation` | same key | blocking poll count |
| `scene-fork-copy` | copies preserving leased color | bytes |
| `scene-fork-{target-rebind,world-color,world-motion-depth,raster-color,raster-auxiliary,raster-motion-depth,canvas,rgb24,authored}` | actual color forks by the operation that requested the new generation | bytes |
| `scene-fork-dead-color` | color forks skipped before a complete RGBA overwrite in the same encode | bytes avoided |
| `scene-fork-before-*` | actual color forks by the first reader, snapshot, unproven writer or encode boundary that kept the copy | bytes |
| `scene-masked-import-copy` | ordered partial import copies | bytes |
| `scene-masked-import-z` | partial hardware depth refreshes | scissored pixels before per-word mask |
| `scene-alias-reclaim` | retained alias bytes | dirty planes (zero means no GPU export) |
| `submission-index` | submitted fence index | queue epoch |
| `oldest-fence-index` | fence index the render owner waited for | queue epoch |

`[draw-frame]` separates source publication work and visual recordings.
Join `route,source,serial`, and use `submissions` as command buffer count.
For `route=visual`, `sample_offset` is absolute game nanoseconds; `next` and
`sample_span` are zero. Missing GPU counts read `-1`.

| Field | Unit |
|---|---|
| `source_objects` | World records admitted at publication or enumerated by visual recording, before draw elimination |
| `visible_objects` | World source records surviving renderer admission and coarse culling, including conservatively admitted records |
| `direct_draw_calls` | Direct calls for the scene, including World, Screen, authored effects and native surface passes |
| `indirect_api_calls` | Vulkan draw-indirect calls |
| `indirect_backend_calls` | Backend indirect calls, including fixed-range calls on devices without count support |
| `indirect_candidates` | World candidates evaluated by GPU visibility |
| `indirect_draws` | GPU-generated indirect draws with nonempty arguments after compaction and instancing |
| `material_buckets` | World material binding groups encountered in raster order |
| `coverage_passes` | Emitted World draws belonging to a multipass coverage recipe |
| `world_batches`, `world_batch_draws` | Ordered model groups consumed and the mesh draws they carry |
| `placement_rosters`, `placement_roster_draws` | Ordered retained actor rosters consumed and the parts they carry |

With `AT1_WORLD_DRAW_SPLIT_TRACE=1`, join `[draw-indirect-bucket]` and
`[world-bucket-boundary]` by frame key, `flush,block,bucket`. Map local
candidate IDs from `first_candidate`. Low-to-high boundary bits encode
material, coverage, depth, scissor, texture, page, order and indirect block.
`[world-materials]` tracks World draws and copies. Screen has its own
`scene-destination-copy` and `scene-exact-z-copy` counts.

`native-program-closure` and `native-program-immutable-color` exercise cold
PSO setup and new dynamic values. `[native-programs]` measures startup
creation. Use `AT1_GPU_FRONTIER_TRACE=FIRST:LAST` with tail tracing off for
source work entering encoders. Join `[at1-gpu-frontier]` and its `-post`
row by frame and serial. Timing of visual output remains in the visual journal.

### Battle stress without a save or a window

Run `tests/benchmark_native_pc_world.py --battle-effects` for two synthetic
QHD scenes. `--scene hymnos-particles` uses 68 overlapping World particles;
`--scene arena-feedback` uses 12 signed blend layers. Both have an opaque
depth blocker. `--effect-data` loads two verified retail materials; omit it
for procedural textures. `--software-vulkan` selects llvmpipe for the test.

```bash
python3 tests/benchmark_native_pc_world.py \
  --battle-report --baseline "$BASE" --candidate "$CANDIDATE" \
  --sdk /path/to/baseline-vulkan --candidate-sdk /path/to/candidate-vulkan \
  --effect-data /path/to/installed-data --queue-timestamps \
  --warmup 1 --samples 3 --repeats 2 \
  --out /path/to/new-results
```

All four scene phases must match RGBA/D32. The tool measures CPU and device
in separate runs. Each batch has four frames and one fence. The default
3 samples × 2 repeats gives 24 frames per scene and revision. Readback,
warmup and counting stay outside scored intervals. For CPU/throughput use
`--no-queue-timestamps`. `--max-regression .5` fails a matched regression only
when it grows by 50% and 0.1 ms in at least two repeats. Completion wait
per frame from a batch measures throughput. GPU intervals sum this frame's
submissions, and differ from host `recording_cpu_ms`/`encode_submit_wall_ms`.

Use `--gpu-work-only` alone for four steady-state frames and counts of passes,
draws, active indirect vertex inputs, compute workgroups and logical copy
bytes. `--battle-report` also produces `battle-summary.md`,
`world-comparison.json` and `battle-gpu-work.json`. Report CPU/GPU quantiles,
matched pixels and work counts separately. These fixtures exercise synthetic
materials or geometry at fixed inputs; validate the real route in PLAYER.
