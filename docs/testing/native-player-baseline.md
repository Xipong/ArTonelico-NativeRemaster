# Windows PLAYER baseline for native ownership changes

Use matching extracted Windows players from the base and candidate commits.
Record both exact source commits from the build receipts. Start each run with
its own copy of the **same** memory card and player settings. Never use a
personal live card for repeatable scripted input. Keep the window size,
WGPU backend, present mode, game data, game speed, audio device and input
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
длинный маршрут с обычным pacing, звуком и отключённой интерполяцией. Для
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
- `submission-index` и `wait-for-submission` связывают отправку с ожиданием
  того же fence по индексу `a` и поколению очереди `b`. `acquire` и
  `present` показывают границы вызова HAL. Событие показа Windows берите из ETW.
- `render-pipeline-miss` и `world-pipeline-miss` включают создание pipeline.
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

Для отдельного захвата RGP установите `AT1_HAL_GPU_PROFILE=1` до запуска
Windows PLAYER. HAL запишет выбранные GPU, backend и драйвер в
`[at1-gpu-profile]`. На Vulkan он включит debug labels и информацию шейдеров
для отладчика. На D3D12 и Metal параметры шейдеров не меняются. Режим не
включает validation, timestamps или readback.

Подключите [Radeon Developer Panel](https://gpuopen.com/manuals/rdp_manual/)
до запуска PLAYER и захватите нужный кадр в Виоле на том же сохранении и
с теми же настройками, что и в A/B. Номер кадра драйвера не равен номеру
исходного игрового кадра: отличайте обычный кадр от промежуточного по
журналу показа. В RGP найдите `native resident world` и сравните время
прохода, эффекты, копии, барьеры и простои. Не используйте FPS захвата как
обычный frame timing. Для этого запустите тот же EXE без флага, readback и
подробной трассировки.

### Scene continuity and state replacement

Motion endpoints are derived from the live scene, not game saves. ELF
replacement, the machine state boundary, and DMAC reset retire both
snapshots and unfinished source transactions. A later run needs two new
consecutive endpoints; an address or source frame repeated after reload is
not evidence of object continuity. Ordinary memory cards remain unchanged.

### Application frame pacing and FreeSync

For a continuous gameplay interval with moving geometry, record successful
source acknowledgements and every shown motion sample. `AT1_SOURCE_ACK_ROUTE=1`
writes both journals on exit. Use `AT1_MOTION_PRESENT_TRACE=FIRST:LAST` when
inspecting preparation. Compare the same input and frame range with
`tools/compare_frame_timing.py --source-acks --motion-presents --range FIRST:LAST
--require-motion-budget 360 4` in addition to the required capture and output
paths. The gate requires complete journals, an original or a verified held HUD
receipt for each source token, and the requested distinct present rate with
P99 at or below 4 ms. Repeats and queued GPU work provide no credit.

For the 60 Hz original-only target, capture the full source ACK journal
with interpolation off and use `--source-acks --range FIRST:LAST
--require-source-p99 16.75`. The candidate needs one ACK per expected
source, a complete journal and P99 at or below 16.75 ms.

For the combined **60 original sources/s and p99 ≤ 16.75 ms** gate, use
`--source-acks --range FIRST:LAST --require-stock-60` on the base/candidate
`public-probe.zip` archives. Select at least 1000 intervals. This additionally
requires observed 60 Hz settings, interpolation off, normal audio and pacing,
original resources (`--no-hd`), a matching raster at 100% or higher, matching
backend/presentation/audio settings and a complete successful probe. Readback
and scene-audit runs cannot satisfy this timing gate. All original tokens must
be acknowledged; repeats and interpolated pictures earn no throughput credit.
The measured source rate is checked separately from its percentile: a smooth
59.7 Hz run does not pass as 60 Hz. Existing audio steering remains unchanged,
so a slower source cadence remains a visible failure. A passed timing gate
does not establish visual equivalence or physical display cadence.

On Windows, test FreeSync separately within the monitor's reported range.
Use DX12 with the Immediate present mode and borderless fullscreen. Verify
the selected mode and tearing flags in a PresentMon capture, then confirm
adaptive refresh in the monitor's live display indicator. These checks
observe different parts of the path. A 240 Hz output cannot scan out a new
non-overlapping frame every 2.78 ms even if the app can record and present at
360 Hz.

### Motion witness

Use the [presented motion witness](../rendering/scene/native-scene-capture.md#opt-in-window-repeat)
with the same isolated save, input tape and raster as the timing run, but
in a separate readback run. A VBlank on another route, a private crop and
an encoded draw do not prove a distinct intermediate present. The witness
binds both retained originals and the interpolated fraction to a successful
`SurfacePresent`. A refused pair must not count as a motion present.

`tests/run_qmap_apron_wgpu.py --world-motion-only` checks world color and
depth; `--complete-motion-only` checks ordered composition with controlled
source pairs. Neither observes a physical display. See [motion ownership](../rendering/presentation/presentation-timing.md#ordered-model-motion-admission).

## Component and diagnostic routes

Use the pinned game HAL SDK (`AT1_LINUX_WGPU_ROOT`, SDK layout
`include/at1/hal.h`, `lib/libat1_wgpu_hal.so`) and intended
Vulkan ICD. Offscreen tests are source/pixel/lifetime evidence, not
Windows display acceptance. Preserve assertions and report skipped private
inputs separately.

| Boundary | Verification from the repository root |
|---|---|
| Authored immutable scene color, cache leases and vertices | `python -m pytest -q tests/rendering/textures/test_scene_texture_seal.py tests/rendering/materials/test_engine_vertex_reuse.py tests/rendering/textures/test_resident_texture_alias.py` |
| Effect vertices, material, surface compositing | `python -m pytest -q tests/rendering/effects/test_effect_renderer_wgpu.py tests/rendering/materials/test_engine_scene_material_wgpu.py tests/rendering/effects/test_surface_compositor_wgpu.py` |
| CPU recipe / geometry / direct HSE and original source | `python -m pytest -q tests/rendering/effects/test_effect_recipe.py tests/rendering/effects/test_effect_projection.py tests/rendering/effects/test_effect_hse_source.py tests/rendering/effects/test_effect_hse_geometry.py tests/rendering/effects/test_effect_projected_hse.py` |
| Native resource ownership, ACK credit and worker modes 0/1/2 | `python -m pytest -q tests/rendering/resources/test_native_resource_runtime.py tests/test_live_submission_depth_wgpu.py tests/rendering/presentation/test_gpu_present_ack.py tests/rendering/presentation/test_present_capture.py` |
| HD resource residency and CPU eviction | `python -m pytest -q tests/test_native_hd.py tests/rendering/textures/test_resident_texture_alias.py` |
| Native build optimizations and blit | `python -m pytest -q tests/build_tools/test_build_optimization.py`; `python tests/run_native_blit_linux.py --out "$AGENT_OUT_DIR/native-blit"` |

The `engine_vertex_reuse_wgpu` fixture executable accepts
`--bench 1`, `--bench 16`, `--bench 128`; repeated and changing groups
measure CPU preparation + GPU upload work, not frame rate. Do not change
the independent output check or treat hash equality as vertex identity.
Keep the old 300-distinct-stream page-streaming test as a distinct guard.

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
| `scene-pipeline-miss` | exact PSO key | success |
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
| `source-cpu-prepare` | command records before packing | palette loads for this source |
| `native-scene-encoder-count` | physical prefixes plus final encoder | whether final encoder handed to worker |
| `motion-record`, `motion-finish` | optional slot ordinal | slot expiry in steady-clock nanoseconds |
| `submission-index` | submitted fence index | queue epoch |
| `oldest-fence-index` | fence index the render owner waited for | queue epoch |

Join both fields to attribute an oldest-fence wait to the earlier submission's
source frame. Include preceding source frames in the trace range. Measure frame
pacing in a separate replay with tracing disabled. `AT1_HAL_QUEUE_TIMING=1`
measures the whole GPU queue. The window title displays a sampled GPU-time
estimate. Set `PS2_GPU_WGPU_TIME` to collect CPU timings, including the time
spent by the submit worker.

The bounded trace emits one `[draw-frame]` row per sealed source scene and
per submitted interpolated scene. Source counters span ordered work between
source seals, including early encode submissions. Sample counters cover all
submitted command buffers of that sample. Join by `route`, `source`, `next`
and `serial`. Sample offsets and spans are in nanoseconds. The `submissions`
field counts contributing command buffers.

| Field | Unit |
|---|---|
| `source_objects` | World source records admitted to the renderer or enumerated by the sample tape, before draw elimination |
| `visible_objects` | World source records surviving renderer admission and coarse culling, including conservatively admitted records |
| `direct_draw_calls` | Direct calls for the scene, including World, Screen, authored effects and native surface passes |
| `indirect_api_calls` | HAL draw-indirect calls |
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

An optional startup `AT1_RENDER_WARM_KEYS` comma-separated list of up to
32 entries isolates a PSO cold miss from ongoing work. Bare decimal or hex
keys select the screen cache, also named explicitly with `screen:`. For World, pair the key with its recorded path,
for example `field:0x30017a03`.
Keep ordinary cold and warmed traces separate.

Set `AT1_GPU_FRONTIER_TRACE=FIRST:LAST` and leave `AT1_RENDER_TAIL_TRACE`
unset to profile dense CLUT and native draws. The renderer records a source
in one encoder across its ordered frontiers. Join
`[at1-gpu-frontier]` and `[at1-gpu-frontier-post]` by frame and serial to
include recording, queue submission and worker time. The render owner may
prepare the next source's CPU arena before the worker hands back the queue.
The `source-cpu-prepare` span is separate from `worker-drain` and GPU
admission. Use untraced comparisons for cadence and latency percentiles.

For retail comparison include 4:3, 16:9 QHD and a 16:10 fitted window,
DX12 and Vulkan as supported; inspect non-interpolated visual baseline
before motion. `PresentMon`/physical display attribution and
source/app ACK metrics are separate: see
[presentation timing](../rendering/presentation/presentation-timing.md).
