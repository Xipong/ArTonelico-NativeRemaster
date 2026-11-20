# Presentation settings, scheduling and measurement

`native/at1_player_settings.hpp` owns the suggested presentation limits:
30, 60, 90, 120, 144, 165, 200, 240, and 0 (uncapped). The Win32 launcher
and the existing host settings menu consume the same list. Custom nonnegative
integer limits remain supported. Settings still use the existing transactional
apply, confirmation, rollback, and persistent INI backend.

## Independent SDL presentation owner

The normal **threaded SDL** window route now separates source ingestion from
native presentation:

1. `show_pixels()` uploads each exact-current source picture into the one retained
   SDL texture, without consulting the presentation cap. The render-queue fence
   can advance immediately; it never waits for a presentation slot.
2. `LatestPicture` in `upstream/runtime/host/presentation.hpp` retains that
   picture's immutable source token. Replacing an unseen picture retires its
   pending pointer token with `false`.
3. The render-owner loop calls `service_sdl_presentation()` after queue work,
   including when the queue is idle or the game waits for its host menu. The
   existing native SDL drawing path presents the retained texture at the
   `Boundary` deadline. Only a completed native call increments `presents`.
4. The first attempt consumes the retained pointer token once, with its real
   result. Repeated native presents do not synthesize game-frame ACKs or borrow
   the latest mutable EE frame ID. Failed/invalidated/shutdown tokens retire false.

Idle waits are bounded by both source-work wakeups and the presentation deadline,
not a fixed source refresh. Whole milliseconds sleep through the existing queue
wait; a sub-millisecond tail yields. Queue processing gets a shorter budget near
the deadline, so a continuously active producer does not intentionally starve the
presenter. An individual slow queue message or native render call can still miss
a deadline. A full missed period drops catch-up debt instead of bursting later.

Changing/rolling back the live cap re-arms the deadline without clearing retained
pixels or altering EE/SPU pacing, audio queues, `PS2_NO_LIMIT`, pause or input-focus
policy. A hidden/minimized window neither presents nor spins on a ready deadline;
restoring it can repeat the retained picture but cannot resurrect a retired token.

The source-bound one-thread, `PS2_TIME`, and `--frames-dir` routes deliberately
remain unchanged. Frame-ID-bound capture is not rescheduled or turned into a
presentation-rate capture. External GS keeps its own presentation contract.

## Independent GPU presentation owner

The same deadline pump now owns the normal **threaded native WebGPU** route.
`set_scheduled_presentation(true)` is enabled only with a native GPU surface,
without external GS, `PS2_ONE_THREAD`, `PS2_TIME`, or `--frames-dir`.

- `gpu::present()` still flushes the source, dispatches its display kernel,
  computes the source's deinterlace selection, advances field history once, and
  submits that work. It does **not** acquire a surface in scheduled mode.
- The GPU owner retains the exact frame token, eight blit words, resolved source
  DAR, and both field regions beyond `g_copy_words`. Ordinary drawing and native
  readback use the disjoint earlier scratch region. Repeats never reconstruct a
  picture from mutable display registers/VRAM or advance source field history.
- Before replacement, presentation, reset/load, suspension or mode teardown,
  `post::drain()` completes the outstanding submit job. Queue ordering protects
  the display fields until the next native blit. Only a genuinely superseded,
  unseen source is retired false; an already consumed frame ID is not re-armed.
- Timer presentation first flushes pending image uploads and emits the current
  GS batch: `submit()` retires its arena/CLUT/decode storage. The old paused-menu
  redraw could assume there was no pending batch; a deadline between GS packets
  cannot. This flush leaves the disjoint retained fields and source history intact.
- `present_again()` uses retained source DAR/deinterlace words. Destination
  width/height follow resize and the host-only postfilter follows the live look
  setting, including while the debug menu holds EE. The retained source tuple
  itself is unchanged. Its viewport and shader use the same resolved tuple.
  `Boundary::begin()` precedes acquire, so a cap veto cannot strand a DX12 image.
- The existing async submit job owns the immutable frame, blit words and surface
  handles. Enqueue is **not** a successful native present. Checked synchronous or
  worker `wgpuSurfacePresent` completion records success/failure and consumes the
  source token once; repeats carry frame zero. Acquire/null-texture/view/present
  failures count once. Supersession, hiding, reset and cap retirement are not
  failed native calls. A terminal device loss cannot race a late completion into
  a second ACK; it remains fatal, without silently choosing another renderer.
- The shared GPU submission limit covers both direct and post-worker live
  work, even with no surface acquisition. Admission waits for the oldest GPU
  fence before staging/encoding another batch and, on the present routes,
  before taking a surface image. A CPU-job drain alone does not retire a GPU
  submission. At most two live submissions overlap (one while exact presented
  capture is armed). This does not change the scheduler's clock or swapchain
  latency hint. Offline diagnostic replay has its own explicit waits.
- `service_sdl_presentation()` now pumps either native backend. The existing
  deadline-aware idle wait and source-queue work budget apply to WebGPU as well.
  Menu polling cannot issue a second scheduled GPU present. Hidden/minimized
  windows drain and retire pending tokens without acquiring or spinning;
  restore may repeat retained pixels but cannot resurrect an old token.
- GS hard/soft reset and load reuse `reset_downloads()`'s render-owner seam to
  invalidate the retained picture and field history. Threaded shutdown disables
  the scheduler and drains completion before final statistics/SDL teardown.
  Live cap preview/rollback re-arms the existing boundary and leaves source
  ownership and EE/SPU/audio pacing unchanged.

A source-bound caller without a GPU surface remains unhandled, leaving the
fallback consumer's ACK ownership intact. Raw GS capture, external GS and the
one-thread routes keep their previous scheduling contract. A higher cap by
itself generates no new simulation or animation poses. The opt-in
[owned midpoint](native-scene-gpu-provenance.md#opt-in-window-repeat) alone may
consume one existing native slot using verified replay scratch; it does not
acknowledge or replace the pending original source.

### Exact final-drawable diagnostics

Explicit `--present-frame` requests on the threaded native route now hold the
selected source at the render-queue boundary until its ordinary capped native
presentation completes. This closes the case where a source was ingested just
after one deadline and superseded before the next. Host event polling remains
active; waits use at most 4 ms slices, and a two-second diagnostic deadline
retires an unavailable capture between native attempts. Existing driver/readback
calls are not interrupted by this deadline. No synthetic source tick or duplicate pointer
ACK is generated. A failed native attempt may retry the immutable picture with
token zero; hide/reset/shutdown cancels the retained request. Ordinary play with
capture unset uses the same queue and presentation scheduling as before.

The final requested source also drains at shutdown without requiring a separate
raw snapshot. The VU fence is issued even when its input ring is empty, because
the final output batch may still be unpublished. Only existing work is drained;
future frame numbers absent from the run are cancelled rather than awaited.
Readback and this intentional source backpressure make capture legs unsuitable
for performance comparison. See [capture semantics](native-present-capture.md).

Portable verification executes the actual `Capture` lifecycle with controlled
texture/readback boundaries, the production GPU presentation functions (76
checks), the real final host drain loop and VU fence predicate, and the actual
sync/post-worker ACK path in all three submit modes. The capture checks cover
exclusive RGB output, failed-presentation retry, immutable source identity,
closed caps, cancellation and source-clock rewind. These are CPU checks, not a
new Windows/GPU/gameplay acceptance run.

## Metrics

`[window-stats]` keeps lifetime EE/presentation/failure/cap/interval counters.
`median_ms`, `p95_ms`, `p99_ms`, and `max_ms` describe at most the last 240
successful presentation gaps; `recent_intervals` states the actual sample count.
Median averages the middle pair for even counts; percentiles use nearest rank.
The window title uses the same snapshot. These are completed native-presentation
call gaps, not GPU execution times, scanout measurements or whole-session tails.
`[present-deadline]` separately measures how late the render owner reserved the
last 240 capped slots, before acquisition/submission. It excludes rejected early
attempts and the first slot at a new rate. `resyncs` counts reservations at least
one whole period late since the last rate change. An absent line means no capped
deadline samples, not zero lateness. `probe_portable.py` publishes this optional
measurement as `presentation_deadline` without altering presentation acceptance.
A scheduled SDL cap normally avoids making capped attempts; timer polls do not
inflate the `capped` counter.

A 120/165/200/240 cap can produce that many native SDL presentations by repeating
the latest picture. It **does not generate extra game animation poses**, change
simulation/audio rate, establish interpolation, or prove high-refresh gameplay.

`tools/compare_frame_timing.py` compares captures with identical game frame IDs.
Without `--range`, it uses the complete capture rather than a fixed scene's frame
numbers. Its result includes median/p95/p99/max, sample count, process CPU totals,
and workload counters. Explicit ranges remain available for matched scenes.

## Validation and bounded component evidence

Use the workspace storage/Python wrappers (no actual game is launched):

```sh
# From the project directory:
/home/xipong/agent-work-main/scripts/agent-storage run --task at-present-cpu -- \
  /home/xipong/agent-work-main/scripts/agent-python -B -m pytest -q -p no:cacheprovider \
  tests/test_host_presentation.py tests/test_compare_frame_timing.py
/home/xipong/agent-work-main/scripts/agent-storage run --task at-present-sdl \
  --keep out/pc-input-receipt.json --keep out/host-presentation.json -- \
  /home/xipong/agent-work-main/scripts/agent-python -B tests/run_pc_input_prompts.py --presentation-only
```

The portable suite currently passes **7 tests**: production header/settings consumers,
source/presentation clock separation, deadline wakeups and work budgets, bounded
statistics, one-shot retained token retirement, live preview/timeout/focus-loss
rollback, save-conflict rollback, persistence and structural owner/capture wiring.
Synthetic timestamps in that suite are algorithm inputs, not performance data.

The Windows no-game fixture compiled and executed exact byte-preserved production
`window.cpp` functions on a **private non-input desktop** using an actual SDL
software renderer. It passed **61 checks**, including legacy source-bound behavior,
source replacement, exact retained rather than latest-EE ACK, repeat/hidden/restore
behavior, live cap change without a new source, and native calls at every requested
rate. Complete `window.cpp` syntax also passed with and without `PS2_GPU`.

The stable bounded component run retained:
`logs/agent-runs/at-present-sdl-final-711454be04e1403980137bae70ad5ad1/kept/out/`.
Each row below is an actual approximately half-second observation, not an FPS
value copied from configuration:

| Requested cap | Fixture source pictures | Completed SDL native calls | Wall seconds | Process CPU seconds |
|---:|---:|---:|---:|---:|
| 60 | 30 | 30 | 0.500000 | 0.015625 |
| 120 | 30 | 60 | 0.501152 | 0.062500 |
| 165 | 30 | 83 | 0.501965 | 0.093750 |
| 200 | 30 | 100 | 0.500000 | 0.093750 |
| 240 | 31 | 120 | 0.500003 | 0.093750 |

The source is a 60 Hz fixture, not actual EE/SPU execution. CPU totals include the
fixture/SDL and are short-window, coarse Windows process accounting. This does not
measure real-game workload, audio fidelity, GPU present/scanout or new animation.
The initial component attempt passed its 61 native checks and both syntax checks,
but its outer receipt refused unrelated concurrent UI-instrumenter source drift;
the focused runner now binds only its actual selected lane's inputs. The stable
rerun above passed. No real-game performance comparison or visual acceptance was
performed by this worker.

### GPU ownership integration checks

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-gpu-present \
  --keep out/gpu-presentation.json -- \
  /home/xipong/agent-work-main/scripts/agent-python -B tests/run_gpu_presentation.py --linux-only
/home/xipong/agent-work-main/scripts/agent-storage run --task at-gpu-pressure -- \
  /home/xipong/agent-work-main/scripts/agent-python -B -m pytest -q -p no:cacheprovider \
  tests/test_gpu_upload_batch.py tests/test_gpu_present_ack.py
```

The portable GPU runner executes the production `present()` / `present_again()`,
surface selection and lifecycle code with controlled WGPU/submit outcomes. It
includes the admitted midpoint, acquire failure and stale-ownership recheck, as
well as exact source ACK and normal repeated presentation. Omit `--linux-only`
to include the Windows CPU fixture and Windows TU syntax when that toolchain is
available. The upload fixture drives the complete production submit path with
simulated outstanding work (sync and both post-worker write modes). It checks
FIFO fence order, wraparound, a full/partially retired queue, capture pressure,
and backpressure before surface acquire. These tests do not open a GPU device.

Both C submit APIs in the pinned wgpu-native v29.0.1.1 use the same underlying
submission and panic inside Rust if it returns an error (including OOM). Neither
API returns a recoverable rejection to C++; a popped WebGPU error scope does not
make a submit retry safe. A terminal callback that returns to C++ is different:
the live owner retires the pending/in-flight source token negatively and does
not present it. The conservative limit reduces overlapping work; it does not
prove that the RX 6800 XT QHD/4× Vulkan OOM seen on the old eight-submission
build is resolved. Recheck that exact source-capture run on real hardware.

Final integrated GPU receipt:
`logs/agent-runs/at1-present-batch-green-d2f1420f1fad456c9b816b8229903164/kept/out/gpu-presentation.json`.
Both 42-check executions and complete `gpu.cpp` Windows syntax passed. The
source-catalog publication uses the portable `shared_ptr` atomic operations,
not the C++20 specialization missing from the installed Windows libc++.
A RED/GREEN regression additionally covers live host-look changes while the
retained source/DAR/field history stay unchanged.

The integrated host rerun passed the **61 real SDL checks** and complete
`window.cpp` Windows syntax with and without `PS2_GPU`:
`logs/agent-runs/at-present-integrated-63cd117f771f4f0080d27d3b5edf0602/kept/out/`.
Use canonical `native/` before `runtime/include/` when checking concurrently
staged System headers. Actual full-game Windows build/run, WGPU/native presented
rates and visuals are recorded separately in [the current integration report](native-first-engine-report.md).
The final real-game sweep reached each requested native cap with about 60 EE
refreshes/s; all seven closing captures, including three 200 Hz runs, are identical.
That evidence does not come from these controlled GPU tests or the SDL rates above.

## Normal-clock Windows opening, 33,400 refreshes

The RU opening probe on the RX 6800 XT used the embedded player SHA-256
`85a240aa3343da37bc51ecc12bf3c807b2d2ff2efdd799b94e46d07a29ad5188`,
1920×1080, DX12/FXC, FIFO, latency hint 1, output cap 60, HD disabled, and
an isolated fresh card. Retail component data was read in place. Without
image readback, the player finished all 33,400 requested refreshes; the
runtime logged 42 localized dialogues with no refusals. It did not establish
arrival at Nemo. The prior leg with one closing snapshot aborted before
returning the launcher JSON (`0xC0000409`); that difference alone does not prove
that readback caused the abort.

| Domain | Observed result |
|---|---|
| Whole measured source run (33,399 intervals) | 54.83 Hz; median 16.83 ms, p95 22.00 ms, p99 42.09 ms; 70 intervals over 100 ms |
| Successful app presentations | 33,969, no failures; 55.91/s over 33,968 intervals |
| Last 240 successful-presentation intervals | median 16.75 ms, p95 39.28 ms, p99 59.70 ms |
| Largest source stall | refresh 30,228: 5,592.23 ms, including 5,589.16 ms in `post_present` handover |

The full sample set is in `logs/agent-runs/at1-ru-story-trace-a0801dc354174d06a7e46790f67d1a6a/kept/out/public-probe.zip`.
At refresh 30,228 the EE spent 99.95% of the interval in `post_present`,
including queue publication and waiting for the render owner to acknowledge
the message. This is neither a GPU fence nor a physical present completion.
That owner can be delayed by earlier GIF work. A preceding cold locale DDS
(`e5ed0e7dc6babf77-ca017aa60ebcf47d-00001e13`, BC3 1024×512) and runtime
pipeline creation are candidates; that log has no leaf timing to attribute
the stall to either one. The 61-refresh cluster at 27,334–27,394 is a separate
case, not automatically the same cause. `--hitch-ms 50 --frame-timing`
adds per-message and cold pipeline observations on a fresh-card, no-readback
diagnostic leg. An unaccounted render message, including a repeated present,
still needs render-owner stage or stack data. These numbers are not scanout,
input-to-photon latency, or FreeSync.

## Same Windows executable: FXC versus app-local DXC

With the same `fe5fc429d60ba48f12de1e1bdb7f4be6edf221f012f67217d9f6333e661537ac`
executable, RX 6800 XT, QHD 4:3, FIFO latency 1, Russian opening locale and
2,570 source refreshes, the only staged files were Microsoft's paired x64
`dxcompiler.dll` and `dxil.dll` (release `v1.9.2609`, version `1.9.2609.5`).
Fresh processes reused the existing driver state; no driver cache was cleared.

| Metric | FXC | DXC |
| --- | ---: | ---: |
| Logged startup shader phase | 59.332 s | 3.753 s |
| Full probe wall time (includes same title/System route) | 111.527 s | 54.516 s |
| Successful app presents per second | 56.14 | 58.33 |
| Largest logged source interval | 1,524.9 ms | 629.02 ms |
| p99 of last 240 successful-present intervals | 22.03 ms | 18.78 ms |

At source frame 1,309 the matching native PSO `0x00007035` took 1,520.694 ms
in `wgpuDeviceCreateRenderPipeline` with FXC and 596.419 ms with DXC; error-scope
polling was zero in both. The two other observed cold variants also took
about 0.6 s with DXC. This distinguishes the remaining cold-PSO stalls from
swap-chain pacing and does not establish a stall-free route.

Three separate exact QHD present readbacks (1,530 title, 2,040 System, 2,460 PC
Settings) matched RGB in every pixel on the two compilers. These used the
original GS title fallback because the stricter native replacement was refused.
The pixel checks are not a physical scanout or all-scenes equivalence claim.
Raw timing: `logs/agent-runs/at1-title-transaction-timing-42a596edac9241c695b85babe1c2fcc9/kept/out/public-probe.zip`
and `logs/agent-runs/at1-title-dxc-live-96d75795a831426d94f62102efa51c04/kept/out/public-probe.zip`.
Lossless crops and exact-frame mapping:
`builds/ArTonelicoNative/private/evidence/dxc-fxc-real-frames-1x-20261120.zip`.

### Ordinary-desktop control on the older FXC build

The QHD windowed RU control on the ordinary desktop used
`71671b7ee333579f8a06b1cc23607fbf56e0231e168ac93c0f5a3d8f42673317`.
The Vulkan adapter was not compatible with that HWND surface; the normal
fallback selected the RX 6800 XT on DX12/FXC with FIFO latency hint 1 and
completed 1,850 requested refreshes. The old title stall reproduced outside
the private test desktop: the render owner spent 5,582.1 ms processing a GIF
message and 1,343.1 ms in the following present message around EE 1,309.
The EE interval at 1,311 reached 6,898.3 ms. This earlier control was not
instrumented at PSO creation and did not sample physical scanout. Receipt:
`logs/agent-runs/at1-visible-gpu-owned-8a96f222333f4356a06eeb8be437f953/kept/out/trace.zip`.

## Windows whole-title retest, no capture

The stricter DMA-source title build `cd908c13891524bd20ada27bbb32508e466997e4b490a213800eedcccfb3de42`
ran the same 2,570-refresh route on DXC/QHD/FIFO1 and finished normally.
App presents: 2,598, zero failures, 58.64/s measured over the entire present
interval span. Last-240 app intervals: median 16.67 ms, p99 19.19 ms. The
largest EE interval was still 494.90 ms at 1,310; pipeline `0x04807034`
was first created in the adjacent render-owner frame (491.93 ms in creation,
0 ms waiting in validation poll). The previous DXC comparison was not a
controlled warmed-driver A/B, so these results do not attribute a speedup
to the title changes alone. The longer opening stall is a separate route.
Receipt: `logs/agent-runs/at1-title-dma-timing-00edc868c46e46b9b1bc91bb07baf3cb/kept/out/timing/public-probe.zip`.

## Matched Windows RU opening inputs on the newer DXC build

`cd908c13891524bd20ada27bbb32508e466997e4b490a213800eedcccfb3de42` ran the
same 85 confirm/control pulses over 33,400 fresh-card refreshes, at 1080p,
FIFO1, app cap 60 and no GPU readback. The RU package hash matched; 42 localized
dialogues, no refusals, no writes to the isolated card, and no Nemo arrival
marker were recorded. The native process exited normally.

| Measured domain | Result |
|---|---:|
| Wall time including startup | 601.114 s |
| App presentations | 33,976, 56.78/s, zero failures |
| Source intervals over 100 ms | 56 (was 70) |
| Worst source interval | EE 27,336, 1,190.83 ms |
| Previously slowest interval | EE 30,228, 1,157.53 ms (was 5,592.23 ms) |

At 30,226 the render owner spent 1,175.695 ms creating PSO `0x00807035`,
with zero waits in validation, out of 1,177.4 ms for its entire present
message. That explains the reproduced wait at EE 30,228 on this build,
instead of attributing it to the immediately preceding locale DDS log.
The separate 27,334–27,394 cluster includes expensive GIF processing and is
not resolved by a cold PSO fix. At EE 27,336, about 1,185 ms went into
render handover. Adjacent PATH3 messages of 511 qwords took 590.2 ms
(375.0 ms render-thread CPU) and 971.4 ms (953.1 ms CPU). The archived
message label says `bytes`, but its field is a qword count. There were no
oldest-fence waits. Attribute the GIF cost before changing raster work:
time tile-list construction and record primitive/list counts, separately
from CLUT pressure, locale intake, submission, and post-worker drains.
Tile-list construction is a candidate, not a measured root cause.
This comparison includes newer source and a different compiler, so it is
not a compiler-only benchmark.
Receipt: `logs/agent-runs/at1-ru-story-dxc-hitch-1e18dfb9014f48d1be651e11b789dd39/kept/out/story/public-probe.zip`.

### Retest with per-GIF attribution

The DXC run on `c2148847…` completed 31,000 EE refreshes with `nemo.at1pack`
and no image readback. At render frame 27,334, a 511-qword PATH3 message took
925.7 ms. The CLUT ring filled and triggered a synchronous submit; 925.30 ms
was inside that submission, versus 0.06 ms for tile lists, 0.17 ms for scene
preparation, 0.04 ms for texture planning and no measured fence/drain wait.
The other slow 511-qword packets in that cluster also filled the CLUT ring.
This rules out tile construction as the dominant cost of those messages.
The retest uses `--hitch-ms`, which itself selects synchronous submission;
it is not an async-vs-sync speed benchmark or proof that skipping palette
loads would be equivalent. `[hitch-gif]` now splits the submission into
buffer prepare/write, encode, finish, queue, release, and poll, alongside
command/load counts, to distinguish host work from the WebGPU boundary.
Receipt: `logs/agent-runs/at1-gif-hitch-breakdown-c6ffe7f3fba144dc8d1726f9172f617f/kept/out/public-probe.zip`.

For the locale-only path, add `--qa-clut-observe` to the existing
`--frame-timing --hitch-ms 50` probe. It leaves every palette load and submit
in place. For a slow full-ring submit, `[hitch-clut]` reports the number of
candidate reuse operations in that epoch and whether its triggering request
would qualify separately. The candidate checks the latest load's source and
current slot, possible writes, and the raw palette/validity of both mirrors.
A pinned Nemo CPU fixture finds 2045 of 2046 ring entries reusable, plus the
triggering request; this deliberately repetitive fixture is not the story
route and does not establish that changing reuse would eliminate its stall.

An isolated candidate in `tests/run_clut_locale_reuse_cpu.py` uses the last
load only, ordinary T4/T8 with a CT32 palette source, unchanged page writes,
and unchanged locale/battle mirror stamps. Its ASan/UBSan A/B reduced 2047
physical palette loads to one and removed the single full-ring submit for
that burst. All eight checkpoints matched, including partial CSA, palette
edits, queued draw, reset, TEXFLUSH and catalogue changes. This is an
emulated palette witness, not a GPU timing test. The archived broad observer
count (12,289 candidates out of 20,460 loads in ten slow full epochs) is not
the new predicate's hit count. The default renderer is unchanged.
Receipt: `logs/agent-runs/at1-clut-locale-ab-65e55f0125f34877992744f459dadff9/kept/out/clut-locale-reuse.json`.

In the Windows DX12/DXC A/B (`7331531c…`, one EXE, 31,000 requested EE
refreshes, FIFO/1, no readback, same Russian pack and controller timeline),
the unmodified policy reached the frame limit. Its narrow observer found
zero eligible loads or triggers in nine logged slow full-ring epochs;
25 full-ring submits occurred over the complete run. A 3,079-command submit
spent 955.74 ms in encoder finish (2.15 ms in encode, 20.83 ms in queue).
With narrow reuse enabled the nine logged slow full epochs also had zero
eligible loads or triggers. This run stopped after EE 27,355 when
`wgpuQueueWriteBuffer` reported `Parent device is lost`; the preceding log
had a 3,370-command full-ring submit. The underlying cause of device loss
is not established, nor is its causality from reuse. The candidate does not
address these observed hitches and was not added to the default renderer.
Future work should reproduce and bound the actual full-ring command shape,
not infer eligible reuse from the earlier broad observer or the CPU burst.
Receipt: `logs/agent-runs/at1-clut-live-ab-0285556360b249feabe9a09265169f35/kept/out/clut-live-ab.zip`.

### Earlier submission at 512 actual palette loads

An isolated same-EXE comparison (`b375e0f7…`, DX12/DXC, same QA profiles,
input and `nemo.at1pack`) used the ordinary ordered flush and submit at 512
loads instead of waiting for the hardware slot-ring limit of 2046. Slot
allocation, palette loads and guest order were left intact. Both arms
reached EE 31,000 with no device loss or present failures. The canonical
default remains unchanged.

| EE 27,300–27,400 | Original ring threshold | Early limit 512 |
| --- | ---: | ---: |
| Maximum commands in one submit | 3,371 | 852 |
| Longest encoder finish on render owner (wall time) | 1,121.15 ms | 142.39 ms |
| Longest EE interval | 1,160.48 ms | 295.88 ms |
| Median EE interval | 89.14 ms | 106.55 ms |
| EE intervals over 50 ms | 62 | 62 |

192,206 load records were executed in each arm in this window. Over the
entire run the control submitted at ring capacity 32 times; the candidate
cut 210 times and never filled the ring. The reduction is in the worst
stalls, not their frequency or an overall frame pacing fix. Timestamp
queries sampled ordinary passes only, not any of the forced cuts; no GPU
compute speedup or live pixel identity can be inferred from this trace.
Twelve CPU checks covered all 512 entries in each of 2,051 palettes,
ordered dependent draws, VRAM and fixture output in direct/post modes.

- Windows raw timing and replay analyser: `logs/agent-runs/at1-clut-cap-live-e02f9379420846c8aa9d152aa627a892/kept/out/clut-cap-live.zip`.
- Executable CPU fixture and private overlay recipe: `logs/agent-runs/at1-clut-cap-cpu-dbcfe28a6a174c4d84d828b49d3cbe8a/kept/out/clut-cap-fixture.zip`.

## Warm only observed render descriptors

Scene setup pre-creates `0x00007035` (VRAM source-alpha), `0x00807035`
(RGBA8 source-alpha, the measured 30,228 stall), and `0x04807034`
(RGBA8 exact GS source-over, the measured first-title stall). The latter uses
the same state conversion as normal draw admission; the C API fixture
checks BMODE=4, no attachment blend and exact cache hits. Optional warmup
failure does not negative-cache the descriptor before the actual draw.
This moves a measured compilation cost before the first picture; it does
does not eliminate that work, change blending, or repair the independent GIF
cluster around 27,336. Windows timing should compare first-title and
30,228 frame intervals separately from launch latency.

Windows `1c1cf101…` (DXC/QHD/FIFO1, 2,570 refreshes) compiled those three
descriptors successfully at startup (251.778 + 493.091 + 485.698 ms recorded
inside pipeline creation) and did not recreate them after startup. The
same route had EE 1,310/1,311 intervals of **16.83/16.83 ms**, versus
494.90/293.55 ms in the earlier DXC run. The whole present span recorded
2,621 successful calls, no present failures; p99 of the last 240 was
18.289 ms. A different 290.24 ms frame at 1,343 remained. It includes
the newly observed cold `0x00107013` additive overlay (267.682 ms), now
added to the startup descriptors and covered by the same CPU fixture.
Do not attribute title pacing to the movie change (that route uses no FMV
override), or treat this run as repeating the late 30,228 story hitch.
Receipt: `logs/agent-runs/at1-live-fmv-and-pace-5194779fce264679a1709f25d8f9abe3/kept/out/live-witness.zip`
(`title-timing.zip`).

The four-descriptor DXC build `0ca21fec0731aa5fbf60255481823a12aec0eddb0b4fea37473c1a34e0b61235`
repeated that no-readback 2,570-refresh title/options route. The additive
PSO compiled at startup in 260.293 ms; EE 1,343 went from 290.24 to
19.77 ms. The longest EE interval from 1,200 to 2,570 was 39.84 ms (zero
over 50 ms). 2,633 successful app presents including 2,632 intervals gave
59.960/s; last-240 p99 was 20.584 ms. Earlier source frames 10 and 113
still took 233 and 243 ms respectively; the introduction and the late story
must not be called hitch-free on this evidence.
Receipt: `logs/agent-runs/at1-next-forest-and-title-28286592e7274355ac0da1ec54ad6e7f/kept/out/result.zip`
(`title.zip`).

## FreeSync capability and fixed scanout control

Read-only checks on the RX 6800 XT host found an active DP path at nominal
240 Hz. AMD ADL `FreeSyncState_Get` returned `current=0x7` (including
`GAMING`), and `FreeSync_Cap` returned `iCaps=0x3f`, `ADAPTIVE_SYNC`, and
60–240 Hz on the mapped display. The borderless-support bit was not set.
`QueryDisplayConfig` did not set Windows' DRR boost flag. These report
driver settings and topology; they do not show whether the game's swap
chain engaged variable scanout.

The passive desktop control measured fixed 240 Hz at the GPU output
(RX 6800 XT → DisplayPort → Odyssey G65B), without changing settings.
Over 5.600 s the median time between active-line crossings was 4.167063 ms
(`D3DKMTGetScanLine`), versus 4.166950 ms between `DxgKrnl/VSyncInterrupt`
events. The two streams matched on 1,335 events (99.40% of IRQs), with
0.024 ms p99 phase residual and no ETW event loss. This measures the GPU's
output timing, not the panel optically. The external receipt contains the
observer source, capture/analyzer commands and raw samples:
`logs/agent-runs/at1-scanout-observer-6cf3c063a58e45aaa59229fb67932855/kept/out/scanout-observer.tar.gz`.

### Windows in-game scanout

On the same Odyssey G65B output, the title test used the normal WebGPU
scheduler, no exact-frame readback, and kept the settings and monitor mode
unchanged. App rate comes from PresentMon for the exact game PID. Raster and
IRQ are independently measured in the same 7.6 s window.

| Mode | App presents/s | Active-line median | IRQ 181 median |
| --- | ---: | ---: | ---: |
| Desktop control | — | 4.167089 ms | 4.167000 ms |
| Windowed Immediate, cap 90 | 90.029 | 4.167061 ms | 4.167000 ms |
| Windowed Immediate, cap 137 | 137.004 | 4.167041 ms | 4.167200 ms |
| Borderless fullscreen Immediate, cap 90 | 90.004 | 11.077364 ms | 11.073500 ms |
| Borderless fullscreen Immediate, cap 137 | 136.999 | 7.361627 ms | 7.357800 ms |
| Borderless fullscreen FIFO, cap 60 | 60.010 | 8.364007 ms | 8.370500 ms |

Windowed Immediate stayed at fixed 240 Hz (`Composed: Flip`, no tearing
eligibility). Fullscreen Immediate reached `Hardware: Independent Flip`
with tearing eligibility. At 90/137, raster–IRQ matching covered 684/1019
pairs (p99 residual 0.0135/0.0119 ms). Fewer than 4% of intervals were
multiples of the fixed 240 Hz period; the physical GPU cadence tracked the
cap change, not just new app frames. This is positive VRR evidence for the
fullscreen route on this monitor, not a steady-cadence pass: the stricter
observer verdict stayed `inconclusive` because only around 92% (90) and
63% (137) of IRQ intervals fell in the requested cap bands. FIFO at 60
showed two scans per displayed frame rather than a fixed 240 Hz control.
The desktop was the fixed control. No proof of panel optics or campaign
performance is claimed. Raw data and per-mode receipts:
`logs/agent-runs/at1-vrr-live-guarded-edb8ddeb683d40afb718ac9d6ed5d7e5/kept/out/vrr.tar.gz`,
`logs/agent-runs/at1-vrr-desktop-control-f45cd3e7e49747be8780b509f5009f12/kept/out/vrr.tar.gz`.

To locate the uneven pacing, join PresentMon's `TimeInQPC + MsUntilDisplayed`
for the game's exact PID and flip chain to the same target's IRQ 181. Use
one-to-one matches within 0.2 ms, discard the first and last 1/3 s of the IRQ
capture, and compare only consecutive IRQ pairs for which both app presents
were matched. This uses the IRQ/PresentMon overlap, not the shorter three-way
raster/IRQ/PresentMon window above. For these matches the p99 timestamp
residual was under 0.034 ms in both series.

| Cap | Paired intervals | App p99 | Scanout p99 | Within ±0.45 ms (app / scanout) | In-band app interval, out-of-band scanout |
| --- | ---: | ---: | ---: | ---: | ---: |
| 90 | 833 | 11.734 ms | 11.841 ms | 803 / 750 | 58 |
| 137 | 1267 | 8.471 ms | 8.353 ms | 1122 / 817 | 327 |

The 137-FPS tail already exists at the app boundary, but the app cadence
alone cannot account for the display-band misses. `MsInPresentAPI` p99 was
0.153 ms at 137 (0.136 ms at 90); the change in present-to-display latency
between adjacent frames had a p99 of +0.537 ms at 137 (+0.507 ms at 90).
The API-call time is not time spent waiting before the call or end-to-end
input latency. Do not retune the global cap based on IRQ jitter alone; separate
render-owner deadline lateness, fence/acquire waits, and present-to-display
variation in the next hardware capture.
