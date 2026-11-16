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
fallback consumer's ACK ownership intact. Native capture, external GS and the
one-thread routes keep their previous scheduling contract. No interpolation or
extra simulation/animation poses are generated by a higher presentation cap.

## Metrics

`[window-stats]` keeps lifetime EE/presentation/failure/cap/interval counters.
`median_ms`, `p95_ms`, `p99_ms`, and `max_ms` describe at most the last 240
successful presentation gaps; `recent_intervals` states the actual sample count.
Median averages the middle pair for even counts; percentiles use nearest rank.
The window title uses the same snapshot. These are completed native-presentation
call gaps, not GPU execution times, scanout measurements or whole-session tails.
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
  /home/xipong/agent-work-main/scripts/agent-python -B tests/run_gpu_presentation.py
```

The GPU runner executes byte-preserved production `present()` / `present_again()`
and lifecycle functions with controlled WGPU/submit outcomes, on both Linux and
native Windows. **42 checks pass on each platform**: source compute submission
without early native calls/ACK, retained frame/blit/DAR, source-only field history,
cap re-arm, all acquire/null-texture/view/present failures, immutable async frame
completion and drain-before-reuse, hidden/restore, reset/load/teardown, repeated
source-ID ACK suppression, terminal-loss versus late-completion arbitration, and
source-bound fallback/cap ownership. This is production ownership-code coverage,
**not actual WGPU device/GS execution or a GPU performance measurement**.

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
