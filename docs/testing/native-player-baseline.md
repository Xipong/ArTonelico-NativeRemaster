# Windows PLAYER baseline

Compare two extracted PLAYERs on the same installed game data, isolated card copies, settings, language, art, audio device and input tape. Record source SHA, EXE hash, build receipt, driver, command and exit code. For stock art use --no-hd or textures original in a resource pack. Start with field movement, dialogue, a battle action and exit, System → PC Settings → Back, and ordinary save/reload.

## Visual and source evidence

```powershell
New-Item -ItemType Directory -Path qa-visual/present
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-visual','--profile','desktop-qhd','--widescreen','1','--frames','8600','--scene-audit','8000,8500','--present-frame','8400','--present-dir','qa-visual/present'
```

Use source ticks observed on the route and read the audit with `tools/summarize_pc_scene_audit.py` --require-complete. Match source tick, fitted rectangle and final drawable. Verify the new owner and check the previous raster producer when changing ownership. Use 4:3 as a separate control.

### Triage short visual regressions

Keep neighboring presented sources and the trigger. Compare stock JP/RU and use 1:1 lossless crops.

| Symptom | First evidence |
|---|---|
| Entire battle map flashes or narrows | Fitted rectangle, ColorId and presented source. [Scanout](../rendering/presentation/native-target-resolution.md) |
| One floor, pipe, character or side layer disappears | Source geometry, material and lifetime in adjacent images. [Side geometry](../rendering/widescreen/native-scene-side-clip.md) |
| Splash has a square edge or one texture blurs | Decoded color/alpha, intended edge, UV bounds, actual sampler and blend. Check another consumer of that material |
| Text or a speaker name jumps | Match title/name/body owner, its ordered ink and the shown source. [UI text](../ui/typography/native-ui-text-consumer.md) |
| Encounter HUD blinks, doubles or jumps | Match frame/fill group, source ID, window receipt and drawable. [Window HUD](../rendering/widescreen/native-window-hud.md) |
| Portrait moves while the balloon stays centered | Event/1.evd dialogues 49/50, both sides at 16:9/125%. Compare portrait, frame, name, ink and tail on the same presented source. [Portrait owner](../rendering/widescreen/native-portrait-panel.md) |
| Camera is too close | Distinguish free field play and authored cut, compare JP framing, and verify projection, clipping and picking |

## Whole-process cost of a scripted route

Keep build-receipt.json beside each executable and run from WSL.

```sh
python tools/benchmark_player_cost.py \
  --before /path/to/base-player --before-sha "$BASE_SHA" \
  --after /path/to/candidate-player --after-sha "$CANDIDATE_SHA" \
  --game-data /path/to/game-data --qa-card-evidence /path/to/qa-card.zip \
  --frames 664 --press 375:start:8 --press 470:circle:8 --press 550:circle:8 \
  --present-frame 600 --present-frame 650 --factor "$TARGET_FACTOR" \
  --output /path/to/new-results
```

Defaults are QHD/100% at cap 60, three alternating CPU/GPU pairs, fresh processes and profiles. --render-percent 125 gives 3200×1800. Proof compares drawable RGB and successful Present sequences. comparison.json scores process wall/CPU and retired GPU queue work. Set `TARGET_FACTOR` to the comparison's actual acceptance goal. The tool defaults to 10× when omitted; that is a benchmark option, not a universal project or release requirement. Report raw paired medians and the observed ratio even if the requested goal is not met. Keep focus and host event delays visible. [Archived handoff routes and exact windows](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/testing/retail-render-handoff.md)

### Matching the continuous renderer on Linux

Use retail AOT from matching inputs, CMake, Ninja, Rust, SDL2, Vulkan and a visible window with stereo audio. Build both revisions with the same observer, plane capture settings and bundled fonts. The observer targets the split display and window modules. Seed a free-running baseline, then replay identical source/epoch/game-time samples and actual SPU callback, tempo and decoder-availability decisions. Both revisions still read and decode audio. The builder records the Vulkan archive, AOT, compiler and executable. By default it builds only the production static renderer and shares the Cargo cache at `REPO/build/vulkan-target` across revisions. Use `--vulkan-target-dir` to select an existing cache or `--sdk` to reuse a source-matched SDK. Use the same mode for both revisions.

```sh
python tools/retail_workload/build.py --revision "$BASE_SHA" --generated "$BASE_GENERATED" --out run/base
python tools/retail_workload/build.py --revision "$CANDIDATE_SHA" --generated "$CANDIDATE_GENERATED" --out run/candidate
python tools/retail_workload/run.py --before run/base --after run/candidate \
  --game-data "$GAME_DATA" --out run/boot --frames 1000 \
  --press 375:start:8 --press 470:circle:8 --press 550:circle:8
```

| Option | Use |
|---|---|
| --warm-shader-cache | Copy each revision's cache from its own proof run. Fresh profiles start cold |
| --software | Build the software-adapter control and select its ICD |
| --state, --card, --frames | Resume matching classic-view state and card through an absolute EE end tick. Cold boot supports widescreen |
| --outputs | Keep selected pixels in addition to RGB and viewport hashes for each shown ordinal |
| --x-server-pid, --pulse-pid, --lock | Include dedicated server CPU, serialize the host |
| --gpu-only --factor 2 | Require 50% lower GPU queue time |
| --gpu-from-source | Attribute work from the previous visual boundary through final retirement |

Compare pad inputs, 15-tick EE checkpoints, source/device PCM and the final memory card. Keep display-hashes.jsonl, seed, receipts and logs. Capture, CPU and GPU measurements run separately.

For Russian text on Linux, use the bundled default Rounded Mplus 1c Medium profile. Its guest tiles are rasterized from the build-pinned font, not substituted with a system font. PT Serif Caption at the Windows profile metrics does not fit every Linux guest tile; keep using the default profile for Linux Russian playback. This does not change Windows GDI metrics.

### Guest checkpoints in input recordings

Recordings and input scripts start with `ps2-inputs 2` and `check-every 15 slices 64`. Every pad row ends with the connection flag and the pressure values for Cross and Square. Each frame hashes registers, scratchpad, guest clock and one of 64 rotating RAM slices. Playback rejects other versions, incomplete pad samples, a different schedule and the retired `pace` directive.

A power-on recording made with `--skip-title-opening` includes `boot-mode at1-skip-title-opening`. Use `--replay` alone to restore this policy after retail ELF validation. The native movie poll still decides when Start is legal. Ordinary power-on replays use the recorded Circle edge. State recordings cannot carry a boot mode. Record older automatic-skip routes again because the controller samples alone cannot identify that startup choice.

The recorder also saves inclusive, one-based ranges of unsuccessful asynchronous archive, DVCI and named SFD polls as `io-wait first last`. The emulation thread counts all eligible polls in order from the start of each recording. An archive still awaiting its CRI grant and explicit synchronous waits do not advance this counter. Replay defers already available data for the recorded misses and waits for real bytes at the recorded completion. Older files without ranges retain first-eligible-poll completion. Independent live runs can complete on different ticks.

Pending GPU-owned bytes retain their receipt. VBlank orders hashes after pad events. Seekable files replace temporary end markers and pipes drain before periodic flush. Close resolves pending samples. Write/flush/close failure exits with 2. Playback stops at the first mismatch.

## Timing in a separate run

Use normal pacing and audio without image capture, readback or scene audit. Private --no-limit diagnosis requires allow_unpaced in windows_private_launch.ps1.

```powershell
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-timing','--profile','desktop-qhd','--widescreen','1','--frames','8600','--frame-timing','qa-timing/frame-timing.txt'
```

```sh
python tools/compare_frame_timing.py --before BASE.txt --after CANDIDATE.txt \
  --range 8000:8500 --output comparison.json
```

--source-acks measures source delivery. [Visual timing](../rendering/presentation/presentation-timing.md) uses [window-stats] and AT1_VISUAL_TIMING=1. Compare 60/70/117/170 FPS and uncapped at identical settings. For input latency and FreeSync on Windows, correlate display events from PresentMon and the screen with the first image that responds.

### EE-to-render handoff and freeze history

Set AT1_RENDER_TAIL_TRACE=FIRST:LAST for a window of up to 256 source frames. Follow ee-present-enqueue, render-message, producer-backpressure, worker drain, fence, encode, acquire and Present on one monotonic clock. For memory use a separate PS2_GPU_MEMLOG interval in source frames.

For long runs use AT1_HITCH_HISTORY_MS=40 (20–5000 ms) with [opening input](../../tests/fixtures/opening-wave-inputs.txt) or the real route. The journal keeps up to 16 EE/source ACK gaps with 125 ms context on either side. Match end=0 to completion by span ID. history_wrapped, omitted, windows_omitted and active_omitted mark incomplete evidence. Use ETW/WPR stacks for driver/application attribution. Measure audio PCM/cue, pause, stop and reload separately.

### Radeon GPU Profiler

AT1_VK_GPU_PROFILE=1 enables debug labels and resource names. Match hardware frame, output ID, sampled time and submission through the journal. Inspect resident World, effects, copies, barriers and gaps. Repeat timing with instrumentation off. [Pass attribution](../rendering/presentation/gpu-pass-timing.md) · [Radeon Developer Panel](https://gpuopen.com/manuals/rdp_manual/)

## Component and diagnostic routes

Set AT1_LINUX_VULKAN_ROOT to the SDK for the checkout and select an explicit ICD. [Portable validation](portable-validation.md) lists inputs and runners. Use [world-motion fixtures](../../tests/run_qmap_apron_vulkan.py) with --world-motion-only or --complete-motion-only to check fractional time, source boundaries, cuts, occlusion and resource lifetimes. Use --present-frame for exact-source PLAYER captures. Report private-input skips.

### Render-tail counters and PSO trial

Include preceding source ticks. Keep missing source IDs visible. Match the fence index and queue epoch in submission-index and oldest-fence-index. AT1_VULKAN_CPU_TRACE_FRAMES adds CPU submit timing.

| Trace event | Fields a and b |
|---|---|
| scene-render-passes | Source raster passes and batched operations |
| scene-{source,destination,exact-z,masked-import,authored-z,fork}-copy | Copy count and bytes |
| scene-fork-* | Fork counts and bytes by requesting operation or first consuming boundary. The dead-color and ct24-elided events count avoided work |
| scene-depth-export | Pure D32 (1) or preserve-high-bits (0), then pixels |
| scene-bind-groups | Descriptor creation and reuse |

For the selected visual audit picture, read World passes and runs from [visual-render]. It also reports direct draws, color and depth copies, copied bytes and world_depth_snapshot_reuses. [visual-authored-depth] counts deferred depth writes and shared passes. The source tape only schedules these draws.

[draw-frame] uses route, source and serial as its key. submissions counts command buffers. For route=visual, sample_offset is absolute game nanoseconds. source_objects counts World records before elimination. visible_objects and indirect_draws use GPU results; -1 means unavailable. Direct calls include World, Screen, effects and native surface passes. Distinguish indirect_api_calls from backend calls, candidates, and nonempty GPU arguments. Model batches, actor rosters and field placement runs each report their group and draw counts.

With AT1_WORLD_DRAW_SPLIT_TRACE=1, join draw-indirect-bucket and world-bucket-boundary by frame key, flush, block and bucket. first_candidate maps local indices. Low-to-high boundary bits encode material, coverage, depth, scissor, texture, page, order and indirect block.

For a separate source encode trace use AT1_GPU_FRONTIER_TRACE=FIRST:LAST (up to three source frames and eight samples per source). The at1-gpu-frontier row reports frame, serial, absolute begin/end and durations scene_ns (scene encode) and suffix_ns (publication bookkeeping). draws and canvases are source records reported after the final prefix. The visual timing journal tracks displayed intervals. [PSO initialization tests](../rendering/scene/shader-startup.md#проверка-изменения)

### Battle stress without a save or a window

[Battle benchmark](../../tests/benchmark_native_pc_world.py) uses a QHD depth blocker plus 68 overlapping World particles (hymnos-particles) or 12 signed blend layers (arena-feedback). Use --battle-effects, --scene and optional --effect-data for verified retail materials. --software-vulkan selects llvmpipe.

```sh
python3 tests/benchmark_native_pc_world.py \
  --battle-report --baseline "$BASE" --candidate "$CANDIDATE" \
  --sdk /path/to/baseline-vulkan --candidate-sdk /path/to/candidate-vulkan \
  --effect-data /path/to/installed-data --queue-timestamps \
  --warmup 1 --samples 3 --repeats 2 --out /path/to/new-results
```

Match RGBA/D32 in all four phases. A batch has four frames and one fence. Warmup, readback and counting stay outside scored intervals. --no-queue-timestamps measures host/throughput. GPU timing sums submissions per frame. --max-regression .5 fails for 50% and at least 0.1 ms growth in at least two repeats. --gpu-work-only reports fixed-frame passes, draws, active vertex inputs, workgroups and logical copy bytes. --battle-report writes battle-summary.md, world-comparison.json and battle-gpu-work.json. Use PLAYER to compare the actual story route.
