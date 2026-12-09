# Windows PLAYER baseline for native ownership changes

Use matching extracted Windows players from the base and candidate commits.
Record both exact source commits from the build receipts. Start each run with
its own copy of the **same** memory card and player settings. Never use a
personal live card for repeatable scripted input. Keep the window size,
Vulkan backend, present mode, game data, game speed, audio device and input
sequence the same. Use original art with `--no-hd` unless testing a particular
HD pack; record the language and pack choices separately. A selected resource
manifest owns its texture choice, so configure original textures in that
manifest instead of combining it with `--no-hd`.

Start with the first playable field, a dialogue with the advance arrow, a
battle from entry through one action and return to field, and System → PC
settings → Back. Repeat a short route after an ordinary save and reload.
Choose actual source frame numbers on your route; the example numbers are not
assertions about when a given scene appears. Save the exact command, including
any repeatable `--press` arguments, with its exit code and launcher log.

## Visual and source evidence

From each PLAYER, with a fresh directory under that run's user-data:

```powershell
New-Item -ItemType Directory -Path qa-visual/present
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-visual','--profile','desktop-qhd','--widescreen','1','--frames','8600','--scene-audit','8000,8500','--present-frame','8400','--present-dir','qa-visual/present'
```

Use the existing source checkout's `tools/summarize_pc_scene_audit.py` with the
launcher's log, matching range and `--require-complete`. The route audit
records `native` and `source-import` selection with the actual fitted rectangle.
Check the actual drawable PPM for art, positions and crop. For a HUD producer
change additionally verify its source owner submitted the expected native draw
(using that owner's receipt or exact trace). Run the no-change
4:3 control separately. If a requested drawable was never presented, no PPM
is written.

### Triage short visual regressions

From a gameplay clip, keep a short interval on both sides of the symptom and
note the build, route, language, source pack and the action that triggers it.
Video time is not an EE tick or a presented source ID. Use the clip to locate
the event, then sample neighboring sources with `--present-frame` and the
scene audit. Compare JP and RU with original art before enabling optional HD
or locale textures; compare lossless crops at the same pixel coordinates.

| Visible symptom | First evidence to collect |
| --- | --- |
| Entire battle map flashes or narrows | Match the fitted rectangle and ColorId to the presented source. Distinguish a missing source from an authored flash or wrong selection. See [scanout ownership](../rendering/presentation/native-target-resolution.md). |
| A floor, pipe, character layer or side area alone disappears | Check its authored geometry, material identity, and lifetime in the previous and next source. A full-width PC frame can still lack one layer. For arena layers see [the original writer boundary](../rendering/widescreen/native-scene-side-clip.md). |
| A splash shows a square, or one texture is unusually blurry | Compare decoded source color **and alpha**, the artist's intended edge, UV/atlas bounds and the effective sampler/blend in the actual draw. Check another consumer of the same material contract before changing it. |
| A label or speaker name jumps or changes face for a frame | Bind the affected rectangle to its actual title, name or dialogue owner. Correlate native draw and text commit with the presented source. See [native UI typography](../ui/typography/native-ui-text-consumer.md). |
| The encounter HUD blinks, doubles or jumps at battle entry | Match the source ID, window receipt and captured drawable over several adjacent sources. Check the frame and fill as one authored group. See [native window HUD](../rendering/widescreen/native-window-hud.md). |
| Portraits move to the sides while a dialogue box stays centered | Capture Shurelia and Lyner in `Event/1.evd`, dialogue 49 and 50. Check both sides at 16:9 and 125%, using the same presented source for the portraits, frame, name, ink and tail. See [portrait ownership](../rendering/widescreen/native-portrait-panel.md). |
| Camera is too close | Identify the exact scene and whether it is free field play or an authored cut. Compare JP framing; change the camera owner before projection, not the final image. Check picking, clipping and the next cut. |

A native migration is done only when the ordinary PLAYER submits the new
owned draw and the corresponding old raster no longer executes. Keep control
animation, order and the remaining consumers' data correct; an image with
`route=native` does not in itself prove source ownership or complete geometry.

## Whole-process cost of a scripted route

For controlled comparisons, use cold processes with independent caches followed
by warm ABBA runs. Measure event-loop stalls and focus changes separately from
unmodified play. Compare guest checkpoints, source pixels and final drawables,
physical depth, source/device PCM and the recorded input. Exercise checkpoint
save/restore in fresh processes and an ordinary game save on the memory card.
[Historical retail handoff runs and exact EE windows](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/testing/retail-render-handoff.md).

Run the following from WSL with both installed Windows players. Copy each
runtime's own `build-receipt.json` beside its executable. Use the same installed
game data, the same QA card if loading a save, and source-frame numbers at which
each drawable should be compared. For example, the following timed route starts
at boot and issues three button presses.

```bash
python tools/benchmark_player_cost.py \
  --before /path/to/base-player --before-sha "$BASE_SHA" \
  --after /path/to/candidate-player --after-sha "$CANDIDATE_SHA" \
  --game-data /path/to/game-data --qa-card-evidence /path/to/qa-card.zip \
  --frames 664 --press 375:start:8 --press 470:circle:8 --press 550:circle:8 \
  --present-frame 600 --present-frame 650 --output /path/to/new-results
```

The default is 2560×1440 at 100% and a 60 Hz presentation cap. Both route drivers accept `--render-percent 125` to reproduce a 3200×1800 render target for a 2560×1440 fitted image. The driver first
compares decoded pixels at the requested source frames. It then alternates the
two builds across three CPU/GPU run pairs, each with fresh process and user
data. Within each CPU or GPU pair, both revisions must deliver the same source
frame sequence and number of successful presents. Each archive records its
settings and executable digest. `comparison.json` retains wall time, lifetime
Windows process CPU and native queue timestamps reported after GPU retirement.
The default gate requires both median paired cost ratios to reach 10× on this
route. Supply additional routes for workloads such as field movement and
battle. Visual agreement covers the sampled frames. CPU and GPU runs are
separate because timestamp collection changes submission overhead.

### Matching the continuous renderer on Linux

A 60 FPS cap and a fixed number of EE ticks can yield different numbers of real
presents on different builds. The native workload tool first records a normal
free-running baseline. It retains every successful display's source frame,
epoch and authored sample time, including repetitions, plus the order, lengths
and timestamps of real SDL callbacks, SPU pushes and tempo waits. The
recorder also captures native voice and music decoder availability at each
consumer decision. A replay still performs the actual archive reads and
decoding, and exposes their results at the recorded SPU boundaries. Both revisions
then evaluate that same input through their normal render, sound and Vulkan
presentation paths. Between recorded images the window waits for source work
through its ordinary event loop. The benchmark drains queued guest work at shutdown.

Prepare the retail generated C++ directory and native game-data installation
from your own source material as described in [SOURCE-BUILD](../../SOURCE-BUILD.md).
The build command creates a fresh Git worktree per revision, builds that
revision's Vulkan SDK and applies the observer only in the new worktree.
The receipt identifies the clean commit, SDK sources, generated input hashes,
compiler, exact changed files and resulting executable. Install CMake, Ninja,
the Rust toolchain, SDL2 development files and a Vulkan driver. Use the same
compiler and host configuration for both builds.

```sh
python tools/retail_workload/build.py --revision "$BASE_SHA" --generated "$GENERATED" --out run/base
python tools/retail_workload/build.py --revision "$CANDIDATE_SHA" --generated "$GENERATED" --out run/candidate
python tools/retail_workload/run.py --before run/base --after run/candidate \
    --game-data "$GAME_DATA" --out run/boot --frames 1000 \
    --press 375:start:8 --press 470:circle:8 --press 550:circle:8
```

Run on an idle host with a visible SDL window and an active stereo audio
device. Both binaries use fresh per-process shader caches by default. Add
`--warm-shader-cache` to copy each revision’s driver cache from its complete
capture replay into each timed run. This measures gameplay after shader
compilation and keeps all submission times, including any remaining stalls.
Native defaults for
the allocator and driver thread pool are inherited. For software Vulkan,
build both sides with `--software` and select the same loader ICD in the
environment. Report the actual adapter and audio backend alongside all ratios.
For a field or battle route supply `--state`, its matching `--card`, and an
absolute final guest tick. The production runtime accepts state resumes in
classic view. Cold boots use widescreen and the title-opening skip.

The proof pass hashes decoded full-resolution RGB bytes and native viewport
metadata for every displayed ordinal. The per-output signatures are stored
in `display-hashes.jsonl`. Use `--outputs` to retain the full pixel files
for particular images alongside the signatures. Its readback comes
after normal window composition so scene and swapchain reuse can execute.
The proof checks each original SPU push and each device callback, and
compares SHA-256 digests over both complete PCM streams. The window uses the
player’s normal controller recorder. Every run compares the inputs consumed
at guest ticks and the chained 15-tick RAM, scratchpad, register and cycle
checkpoints. Default image ordinals include the first sampled source after
each scripted input. Every
measured run checks authored timestamps, successful outputs, source
acknowledgements, audio event and byte counts, and the final memory card image
against the original seed.

`comparison.json` contains paired process CPU seconds, process plus private
server CPU seconds and Vulkan queue timestamp totals. CPU and GPU timings
come from separate processes with full startup, cold caches and teardown.
Pass `--x-server-pid` and `--pulse-pid` to charge dedicated X11 and PulseAudio
servers, including final output retirement (`xdpyinfo` and `pactl` must be
on PATH). Use the same `--lock` for competing jobs on the benchmark host.
The default threshold is 10 for each of the three median paired ratios.
Use `--gpu-only --factor 2` to require a 50% reduction in the sum of Vulkan
submission times. This mode retains the complete image and replay checks. Add
`--gpu-from-source 1600` to require the same reduction for a room reached
during a boot route. This interval includes every submission after the last
visual preceding the requested tick through final queue retirement.
Use the same queue-timing implementation on both builds. The opening timestamp
follows swapchain image availability and the closing timestamp precedes Present.
A single route, software device or selected set of images describes that
specific workload. Retain the seed, per-run receipt, log and captured files
when evaluating additional scenes or hardware.

### Guest checkpoints in input recordings

The `ps2-inputs 1` recording samples the CPU registers, scratchpad, guest clock
and one rotating EE RAM slice at each VBlank. When a device still owns some
bytes of that slice, the recorder retains their immutable source and snapshots
the other bytes at the same VBlank. It folds completed samples into the hash
chain in frame order and writes each pad event before its frame's checkpoint.
Every 60 frames the recorder flushes the input history. A seekable file carries
a temporary v1 end record at each unresolved checkpoint. Once the exact hash
is ready, the recorder updates that position and publishes its checkpoint tag.
A pipe drains the outstanding samples before its periodic write. Closing a
recording or requesting a report resolves every outstanding checkpoint.
An unsuccessful write, flush or close produces a diagnostic and exit code 2.
Replay resolves the prefix before its 15-frame checkpoint so a mismatch stops
at the recorded frame.

## Timing in a separate run

Repeat the same route without capture, readback, scene audit, dummy audio or
`--no-limit`. Create the isolated user-data directory first and use a new
output name. Both compared revisions must support `--frame-timing`. Do not compare timing against a visual capture.

Use normal pacing for visual checks too. Serialize test windows and avoid
overlapping a GPU/CPU measurement with a build. If a short diagnostic explicitly
needs `--no-limit`, set the JSON boolean `"allow_unpaced": true` for
[`windows_private_launch.ps1`](../../tools/windows_private_launch.ps1). The
private runner otherwise refuses the launch before starting a child. This does
not change the public PLAYER's options or the display FPS cap.

```powershell
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-timing','--profile','desktop-qhd','--widescreen','1','--frames','8600','--frame-timing','qa-timing/frame-timing.txt'
```

Use `tools/compare_frame_timing.py --before BASE.txt --after CANDIDATE.txt
--range 8000:8500 --output comparison.json` on matched logs. The samples are
**source refresh intervals**, not time between GPU presents or GPU time.
Retain the production `[window-stats]` output independently for native
presentation statistics. For texture streaming, measure cold first appearance
and a warm revisit separately, checking that stock artwork shows while a
replacement is pending. Do not attribute a different path or a different
scene to frame pacing.

### EE-to-render handoff and snapshot attribution

Use a separate bounded diagnostic run with `AT1_RENDER_TAIL_TRACE=8000:8120`
in the player's process environment (choose markers on the matched route).
Keep normal pacing; do not combine with `PS2_HITCH_LOG`, which can switch the
submit path, or VU0 verification, which runs the reference interpreter too.
Use the existing tail trace for the render message, worker drain,
indexed-fence wait, encode, submit, acquire and present.

- `ee-present-enqueue` covers publishing the present marker with its preceding jobs.
- `ee-render-flush` covers publishing the flush marker and waiting for the
  render owner to finish preceding work on the GPU. Field `a` is the observed
  flush completion counter.
- `producer-backpressure` with route `ee-to-render` records stalled pushes to
  the native render ring. Its interval describes the wait for queue space.
- `scene-source-copy`, `scene-destination-copy`, `scene-exact-z-copy`:
  recorded scene-encoder copy counts in `a` and logical bytes in `b`. Sum
  across encoder calls for the same render marker. The shared interval is
  CPU recording context, not GPU copy time or an interval to sum across
  planes. Transfer, authored and presentation copies are not counted here.
- `scene-bind-groups` and `scene-texture-import`: creations/misses in `a`,
  reuse/hits in `b`. An import cache hit does not consume a physical
  submit-budget charge; no CPU duration here is a GPU timing.
- `scene-texture-residency`: bytes currently owned by `TextureDecoder` in
  `a` (take the maximum, not a sum), budget evictions in `b`; `scene-texture-revised`
  counts changes to an existing cache key's source revision in `a`. Neither
  number includes textures pinned outside the cache by active GPU consumers.
  Sweep residency budgets only when capacity evictions, not source revisions,
  account for repeated imports on the live route.

Correlate these spans on the monotonic timestamp, not by assuming that an EE
tick, marker and displayed frame are equivalent. Report source intervals and
physical display timing from the separate uninstrumented run.

### Длительный поиск фризов

Задайте `AT1_HITCH_HISTORY_MS=40` в окружении Windows PLAYER и повторите
длинный маршрут с обычным pacing, звуком и фиксированным лимитом вывода. Для
первого прохода используйте тот же набор входных действий с `--frame-timing`
и отдельным профилем. Для кампании подходит
[ввод до первой волны](../../tests/fixtures/opening-wave-inputs.txt).
Холодный запуск и повтор с прогретым драйвером записывайте отдельно.

Журнал срабатывает на паузу между границами EE или успешными ACK исходников
длиной от указанного порога (20–5000 мс). При штатном выходе он выводит до 16
окон с 125 мс контекста с обеих сторон интервала. `begin` и `end` используют
монотонные наносекунды. Строка с `end=0` показывает операцию, выполнявшуюся в
момент срабатывания. Последующая запись с тем же `span` содержит её полный
интервал. `frame=0` оставляет для привязки монотонное время, например у
чтения ресурса. Паузы меню видны в интервалах `menu-hold`.

- `source-enqueue`, `source-receipt-wait`, `render-message` и
  `producer-backpressure` показывают, кому принадлежала работа при ожидании
  EE. У `render-message` поля `a` и `b` содержат тип сообщения и его
  первый аргумент.
- `hse-admission-turn` измеряет публикацию графа на EE. Рендерер регистрирует
  обработку маркера в `hse-admission-consume`. Поле `a` связывает маркер
  с подготовкой эффекта и добавлением в ленту. EE публикует следующие фигуры
  без чтения результата.
  В `hse-admission-result` значение `b=1` означает отказ, `2` — добавление
  в ленту, `3` — устаревшее поколение, `4` — ошибку renderer.
- `submission-index` и `wait-for-submission` связывают отправку с ожиданием
  того же fence по индексу `a` и поколению очереди `b`. `acquire` и
  `present` показывают границы вызова Vulkan. Событие показа Windows берите из ETW.
- `[native-programs]` измеряет создание конечного набора Vulkan-программ до первого кадра. Материалы кадров используют готовые программы.
  Поля `a` и `b` содержат ключ и путь геометрии. Для разделения работы
  приложения и драйвера используйте CPU stacks из отдельной записи WPR.

`history_wrapped`, `omitted`, `windows_omitted` и `active_omitted` указывают
на неполное окно. `collected_until` указывает границу правого контекста,
когда сеанс завершился сразу после фриза. Для запуска, зависшего до
штатного выхода, используйте внешнюю запись ETW.

For an audio change, use a separate normal-audio run; record the selected cue,
one pause/resume and stop, and retain continuity and reset evidence. An
isolated mixer fixture or a shared ADMA counter alone does not establish
producer-to-device ownership. Derived caches and pending work must be cleared
on load/reset or rebuilt from verified saved inputs; no new save-state format
is needed for transient diagnostics.

Record failures and untested steps explicitly. A successful Windows build,
image readback, or synthetic replay alone is not an accepted gameplay run.

### Захват Vulkan на AMD

Для отдельного захвата RGP установите `AT1_VK_GPU_PROFILE=1` до запуска
Windows PLAYER. Vulkan запишет выбранные GPU, backend и драйвер в
`[at1-gpu-profile]`. Он включает Vulkan debug labels и имена графических
объектов для отладчика. Режим не
включает validation, timestamps или readback.

Подключите [Radeon Developer Panel](https://gpuopen.com/manuals/rdp_manual/)
до запуска PLAYER и захватите нужный кадр в Виоле на том же сохранении и
с теми же настройками, что и в A/B. Номер кадра драйвера не равен номеру
исходного игрового кадра: сопоставляйте его с номером вывода, игровым
временем выборки и GPU submission по журналу показа. В RGP найдите
`native resident world` и сравните время
прохода, эффекты, копии, барьеры и простои. Не используйте FPS захвата как
обычный frame timing. Для этого запустите тот же EXE без флага, readback и
подробной трассировки.

### Scene continuity and state replacement

Visual owner channels and resource events derive from live native state.
ELF replacement and the machine state boundary create a new epoch, retire
unfinished publications and rebuild owners from authoritative saved inputs.
Reusing an address after reload does not establish object continuity. An
in-flight immutable lease remains valid until its GPU consumers finish.

### Application frame pacing and FreeSync

Keep EE at 60 Hz and compare the same isolated input route at output caps
60, 70, 117, 170 and an uncapped setting supported by the test machine.
Record CPU render time, GPU timestamp intervals and Present gaps separately.
`AT1_VISUAL_TIMING=1` retains per-output samples in memory; the public probe
enables it with `--frame-timing`. Use:

```sh
python tools/compare_visual_timing.py --before BASE.zip --after CANDIDATE.zip \
  --range FIRST:LAST --output comparison.json
```

A stable fingerprint is a repeated evaluated state even when Present runs
quickly. A changed fingerprint is evidence about renderer inputs; offscreen
changes do not prove distinct displayed pixels. The tool reports unknown
fingerprints and incomplete GPU coverage explicitly. Overflowed or truncated
journals are refused. `AT1_VK_QUEUE_TIMING=1` supplies GPU timestamps in a
separate run, joined by ordinary submission index.

`compare_frame_timing.py --source-acks` remains useful for EE/source handoff
diagnostics. Its complete-source 60 Hz gate measures that specific route;
it is not a requirement to show every source marker at an arbitrary output
rate. Output cadence does not acknowledge extra gameplay ticks.

Test physical Display Latency separately by correlating accepted input,
the first image showing its result and actual display events. On Windows,
record the selected presentation mode and display attribution with PresentMon,
and verify FreeSync on the monitor within its supported range. Present return,
GPU completion and a swapchain latency hint are distinct observations.

### Visual sampling evidence

Use the same isolated save, input tape and raster in a separate readback run.
`tests/run_qmap_apron_vulkan.py --world-motion-only` checks world color and depth;
`--complete-motion-only` checks the ordered composition. Exercise fractional
times, source anchors, occlusion, cel/atlas changes, clip switches, births,
retirement and pause/resume. Do not modify the source pixel oracle to match
a premature discrete transition.

`--present-frame` captures an exact source-time drawable for source equivalence.
It does not prove motion between source timestamps or physical scanout. See
[visual owner timing](../rendering/presentation/presentation-timing.md) and
[scene capture](../rendering/scene/native-scene-capture.md).

## Component and diagnostic routes

Use the pinned game Vulkan SDK (`AT1_LINUX_VULKAN_ROOT`, SDK layout
`include/at1/vulkan.h`, `lib/libat1_vulkan.so`) and intended
Vulkan ICD. Offscreen tests are source/pixel/lifetime evidence, not
Windows display acceptance. Preserve assertions and report skipped private
inputs separately.

| Boundary | Verification from the repository root |
|---|---|
| Authored immutable scene color, cache leases and vertices | `python -m pytest -q tests/rendering/textures/test_scene_texture_seal.py tests/rendering/materials/test_engine_vertex_reuse.py tests/rendering/textures/test_resident_texture_alias.py` |
| Effect vertices, material, surface compositing | `python -m pytest -q tests/rendering/effects/test_effect_renderer_vulkan.py tests/rendering/materials/test_engine_scene_material_vulkan.py tests/rendering/effects/test_surface_compositor_vulkan.py` |
| CPU recipe / geometry / direct HSE and original source | `python -m pytest -q tests/rendering/effects/test_effect_recipe.py tests/rendering/effects/test_effect_projection.py tests/rendering/effects/test_effect_hse_source.py tests/rendering/effects/test_effect_hse_geometry.py tests/rendering/effects/test_effect_projected_hse.py` |
| Resource lifetime, presentation receipts and capture | `python -m pytest -q tests/rendering/resources/test_native_resource_runtime.py tests/test_live_submission_depth_vulkan.py tests/rendering/presentation/test_present_capture.py` |
| HD resource residency and CPU eviction | `python -m pytest -q tests/test_native_hd.py tests/rendering/textures/test_resident_texture_alias.py` |
| Native build optimizations and blit | `python -m pytest -q tests/build_tools/test_build_optimization.py`; `python tests/run_native_blit_linux.py --out "$AGENT_OUT_DIR/native-blit"` |

The `engine_vertex_reuse_vulkan` fixture executable accepts
`--bench 1`, `--bench 16`, `--bench 128`; repeated and changing groups
measure CPU preparation + GPU upload work, not frame rate. Do not change
the independent output check or treat hash equality as vertex identity.
The fixture prepares 300 distinct vertex streams, then redraws the first frame and compares its pixels with the original.

### Render-tail counters and PSO trial

`AT1_RENDER_TAIL_TRACE=FIRST:LAST` supports at most 256 source frames;
compare only matched ranges and leave dropped source IDs visible.
The trace records EE World lease waits of 50 microseconds or longer.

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

Join both fields to attribute an oldest-fence wait to the earlier submission's
source frame. Include preceding source frames in the trace range. Measure frame
pacing in a separate replay with tracing disabled. `AT1_VK_QUEUE_TIMING=1`
measures the whole GPU queue. The window title displays a sampled GPU-time
estimate. Set `AT1_VULKAN_CPU_TRACE_FRAMES` to collect CPU timings, including the time
spent by the submit worker.

The bounded trace emits `[draw-frame]` rows for source publication work and
visual recordings. These routes identify work stages, not classes of
displayed images. Source counters span ordered work between publication
boundaries, including early encode submissions. Visual counters cover all
submitted command buffers of one recording. Join by `route`, `source` and
`serial`. For `route=visual`, the existing `sample_offset` field contains the
absolute game time in nanoseconds; `next` and `sample_span` are zero.
The `submissions` field counts contributing command buffers. The
`visual-record-submit` session event measures CPU recording through submission;
the visual timing journal joins output, source publication, epoch, game time,
queue submission and Present without reconstructing scene pairs.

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

Draw counts cover scene construction. Swapchain blits and host overlays live
in the presentation route. A World source record may describe a mesh or one
authored placement. Per-pixel alpha, depth and occlusion still act during raster.

The GPU count is copied only inside the diagnostic range and mapped after
submission with the ordinary completion poll. A missing GPU result is
reported as `-1` for `visible_objects` and `indirect_draws`. For a detailed
trace, also set `AT1_WORLD_DRAW_SPLIT_TRACE=1`. Join the count and roster from
`[draw-indirect-bucket]` to `[world-bucket-boundary]` by the frame key and
`flush`, `block` and `bucket`. The roster contains block-local candidate IDs
in raster order. Use the bucket's `first_candidate` to map them to its World
paint ordinals. Boundary reason bits from low to high are material, alpha
coverage, depth domain, scissor, texture, GPU resource page, composition
order and indirect block. Several bits can describe one boundary.

`[world-materials]` also reports direct World material and effect draws,
color/depth snapshot copies and bytes. Ordinary World materials use
hardware blending and depth directly. Effects that read the destination
request an ordered snapshot. The `scene-destination-copy` and
`scene-exact-z-copy` counters count Screen copies, and
`scene-world-effect-copy` counts World copies.

`native-program-closure` and `native-program-immutable-color` verify that
previously unseen material values never request driver compilation after
startup. Program creation time is reported by `[native-programs]`; measure it
separately from source recording and GPU execution.

Set `AT1_GPU_FRONTIER_TRACE=FIRST:LAST` and leave `AT1_RENDER_TAIL_TRACE`
unset to profile source resource work that enters GPU encoding. Join
`[at1-gpu-frontier]` and `[at1-gpu-frontier-post]` by frame and serial when
that work is submitted through the worker. Owner updates and composition
publication can complete on the CPU without submitting a command buffer.
These spans do not describe the independently scheduled visual output;
use its timing journal for recording, submission and Present. Use untraced
comparisons for cadence and latency percentiles.

For retail comparison include 4:3, 16:9 QHD and a 16:10 fitted window,
the supported Vulkan present modes; compare exact source timestamps with the
retail baseline, then validate fractional game times through the same render
path. `PresentMon`/physical display attribution and
source/app ACK metrics are separate: see
[presentation timing](../rendering/presentation/presentation-timing.md).

### Battle stress without a save or a window

`tests/benchmark_native_pc_world.py --battle-effects` runs deterministic
2560×1440 **reconstructions**, not an EE replay. Use `--scene hymnos-particles`
or `--scene arena-feedback` to benchmark a single effect; default is both:

- **Hymnos particles:** inspired by Shurelia's Hymnos in the opening Elma-2
  battle; 68 overlapping native World particles in front of and behind an
  opaque depth blocker. The count is from the matching strips in
  the retained source census at tick 30525; camera, sizes, placement, order
  and tags in the stress scene are controlled inputs, not a reconstruction of
  that exact frame. When supplied, `--effect-data` extracts and checks the
  hashes of the two retail effect materials from the installed archive. The
  GPU fixture uses decoded immutable RGBA32, not a CLUT upload benchmark.
- **Arena feedback:** 12 deliberately overlapping signed blend layers over
  the arena plus the same blocker. It isolates destination-dependent
  rendering and is not a named retail monster or arena.

```bash
python3 tests/benchmark_native_pc_world.py \
  --battle-report --baseline "$BASE" --candidate "$CANDIDATE" \
  --sdk /path/to/baseline-vulkan --candidate-sdk /path/to/candidate-vulkan \
  --effect-data /path/to/installed-data --queue-timestamps \
  --warmup 1 --samples 3 --repeats 2 \
  --out /path/to/new-results
```

Omit `--effect-data` for explicitly procedural textures. Use
`--software-vulkan` for llvmpipe, including timing comparisons on that
adapter. Do not extrapolate its device execution time to hardware FPS.
The script first requires matching RGBA/D32 on the same adapter for all
four phases of each scene, with an independent foreground/depth check per
phase. Pixel readback runs outside the timing and work-count passes.

The CPU and device timings are collected in separate runs. Each sample
batch contains four frames and a single completion fence; the default
3 batches × 2 repeats give 24 individual frames per scene and revision.
`--queue-timestamps` is enabled by default for battle timing.
`--battle-effects --no-queue-timestamps` selects CPU/throughput timing only;
`--battle-report` includes device timings and work counts. Readback,
warmup, diagnostic counts, builds and logging are excluded from scored
intervals. Increase `--samples` for better tail statistics; on a small
sample P95/P99 may be the maximum.

- `recording_cpu_ms`: CPU time on the recording thread per frame.
- `encode_submit_wall_ms`: wall time for host recording/submission per frame.
- `vulkan_submission_ms`: sum of Vulkan timestamp intervals for that frame's
  submissions (GPU execution on hardware, software execution on llvmpipe).
- `completion_wall_ms_per_frame_from_batch` and `fence_wait_ms_per_frame_from_batch`:
  throughput and residual fence wait averaged across four frames, **not**
  per-frame latency.

A simple diagnostic flags growth of at least 50% and 0.1 ms in frame
P50/P95/MAX or the batch throughput median. The same metric must cross both
thresholds in at least two matched repeats before it counts as a regression.
A one-off spike stays in the report. `--max-regression .5` fails the command
on a confirmed regression and requires at least two repeats.
No repeated-leg veto or hardware-only restriction. All comparisons use the
same adapter and authored inputs. This is a coarse steady-state performance
guard, not a test of frame presentation, animation/interpolation, or the
whole game's latency.

For a GPU work comparison without clocks, add `--gpu-work-only` and omit
`--queue-timestamps`, `--max-regression` and the timing sample options.
This runs the same scenes through the selected Vulkan adapter and reports
four steady-state frames per revision. It uses hardware Vulkan by default;
`--software-vulkan` also works for comparing the command stream, but can
select a different renderer path if its features differ from the hardware.
For indirect draws it reads the device-generated active draw records and
vertex × instance counts, not the maximum argument capacity.

`battle-gpu-work.json` reports before → after separately for render passes,
draws, vertex inputs, compute workgroups (with World culling labeled), and
logical copy volume. The observation readbacks are excluded. Copy texels
count image-to-image commands; copy bytes are logical payload for RGBA8,
raw Z and D32 attachments, not bandwidth. Vertex inputs are not shader
invocations, workgroups may run different shaders, and the report does not
estimate ALU instructions, VRAM traffic, hardware time or FPS. Pixel and
depth agreement is required; the command counts are diagnostics, not
assertions about the renderer's architecture.

Use `--battle-report` in place of `--battle-effects --queue-timestamps`
when checking the entire test. A single invocation produces
`battle-summary.md` and the detailed `world-comparison.json`: total wall
time including builds, per-stage wall time, per-frame CPU and Vulkan
p50/p95/p99/max, completed-batch time, the matched pixels, and GPU work
before/after. The combined quantiles pool individual samples from selected
scenes, rather than averaging their percentiles. Per-scene tables show all
quantiles and work counts with before/after deltas. Only the completion and
fence metrics are reported as batch averages. CPU and device timings
come from different paired passes; they are not added into a frame time.
Both timing modes use the same actual per-frame samples for statistics
and the timing guard. `--gpu-work-only` remains available for an untimed
comparison.
