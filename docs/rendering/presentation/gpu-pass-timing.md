# Vulkan pass timing

Enable `AT1_VK_PASS_TIMING=1` for the per-list timestamp journal.
`AT1_VK_QUEUE_TIMING=1` enables queue timing independently and changes the
acquire semaphore wait scope. For cache measurements leave
`AT1_VK_GPU_PROFILE` off to preserve the persistent pipeline cache.
Use `AT1_VK_PASS_INVOCATIONS=1` on a separate run to collect supported
vertex, fragment and compute invocation counters.

| Scope | Attribution |
|---|---|
| `render_pass` | Dynamic rendering envelope, including load, store and clear |
| `graphics` | Consecutive draws with one pipeline within the pass |
| `compute` | One dispatch |
| `transfer` | Fill, copy or direct upload |

Match submission, list and pass/scope identifiers. `source-scene` records
source materialization, `visual-picture` records deferred image production,
and `device-upload` records staged uploads. Pipeline handles apply within one
run. Correlate runs by source tick and compiled shader/creation labels.

Timestamp scopes can nest and overlap. Use exact queue intervals for cost and
`AT1_VK_TRACE=1` or `source-plan`/`host-encode` traces in a separate run for CPU
work. Keep readback and invocation queries on separate runs from timing.

Cancelled lists are excluded. Indices become valid after successful submit.
The profiler reads availability after normal timeline completion and emits its
footer on clean shutdown. Missing samples appear as `null`; pending, skipped,
dropped and unavailable counts identify incomplete coverage. Use one device
journal per log. `AT1_VK_PASS_QUERIES` (8192 default, 65536 max) bounds one list;
`AT1_VK_PASS_MAX_SCOPES` (500000 default, 2000000 max) bounds retained scopes.
`AT1_VK_PASS_FROM_SUBMIT`/`AT1_VK_PASS_TO_SUBMIT` select retained submissions.

## Ordinary Field chart comparison

`AT1_VK_FIELD_CHART=0` keeps GPU matrix composition for ordinary Field
draws. The default admits larger meshes (at least 12 emitted vertices) or
already changing poses with at least six vertices. Certified binary32
matrix products occupy the existing billboard slot; authored pose data,
material bindings and the 224-byte uniform ABI do not grow. Tiny held quads,
special panorama/floor/particle programs and uncertain matrix products keep
the general shader. A moving camera may still refresh a larger held pose's
packed slice, so compare CPU recording/upload traffic as well as GPU timing.

The shared camera chart is independently controlled by
`AT1_VK_CAMERA_CHART=0`. It keeps the 224-byte object pose and shares
a 256-byte camera block (128 bytes of raw view/projection plus certified
projection columns and flags). An identity World model consumes the entire
camera chart; a translation-only model or a billboard with canonical/camera
axes consumes its first three columns and evaluates the remaining anchor
products in the original order. Camera changes do not rewrite small held
object poses. At most two common billboard bases are retained per numeric
camera; other axes use the original path. Disable both switches to compare
against entirely GPU-composed matrices.

For a matched A/B, use the same PLAYER and driver, route and settings with
the flag set to 0 and 1. Compare ordinary World graphics scopes and indirect
culling, then total GPU work per present. Run the
`native-field-chart` Vulkan fixture (also in `native-pc-materials`) for
RGBA8, R32 and D32 equivalence independently of timing.

## Radeon and cache comparisons

Build the PLAYER from the revision under test. On native Linux with the
physical RADV adapter, verify the device with `vulkaninfo --summary` and run
with the same card, state, input tape, visible window, audio and settings.
Use QHD, 100% render scale, FIFO, 60 FPS and interpolation off for the original
Viola-exit and battle-entry comparison. Give cold and warm runs independent
user directories and copies of the input card.

Use `AT1_VISUAL_TIMING=1 AT1_SOURCE_ACK_ROUTE=1 AT1_VK_PASS_TIMING=1` for pass
attribution. For a Mesa cache comparison, keep `AT1_VK_PIPELINE_CACHE=off`
and copy the cold run's Mesa cache to the warm run. For a project cache
comparison, keep Mesa cache seeds identical and use `record` then `replay`.
Copy the verified `native-vulkan-pipeline-cache.bin` from the cold user
profile to the same relative location in the warm profile. On Windows use the
physical AMD Vulkan driver and control the driver cache separately with AMD
Software. Keep the original card and player profile outside the run directories.

```sh
python tools/retail_workload/build.py --revision "$REV" --generated "$GENERATED" --out run/detail
python tools/diagnose_present_stall.py native.log --gpu-passes --rank-by gap --lookback-submissions 32 --limit 8
python tools/diagnose_present_stall.py native.log --gpu-passes-only --submission "$SUBMIT"
python tools/compare_visual_timing.py --before before/native.log --after after/native.log \
    --require-complete-gpu-work --output comparison.json
```

Find the largest `render_pass` envelopes, then their graphics, compute and
transfer scopes, including submits before the next Present. Compare Present
gaps separately. `gpu_work_per_successful_present` includes intervening work
and failed presents; the full run includes work after its final Present.
Repeat with profiling off to quantify instrumentation overhead. Compare guest
checkpoints and input, then capture pixels separately.

## llvmpipe LLVM attribution

Use Mesa linked to LLVM 19.1. Build the observer and clock, select the same
llvmpipe ICD for all three invocations, and preserve the route arguments.

```sh
cc -std=c11 -O2 -fPIC -shared tools/retail_workload/llvmpipe_llvm_probe.c -o libllvmprobe.so -ldl -pthread
cc -std=c11 -O2 tools/retail_workload/llvmpipe_clock.c -lvulkan -o llvmpipe-clock
./llvmpipe-clock > clock-before.txt
AT1_VK_PASS_TIMING=1 AT1_VK_QUEUE_TIMING=1 AT1_VISUAL_TIMING=1 \
  LD_PRELOAD="$PWD/libllvmprobe.so" AT1_LLVM_COST_FILE="$PWD/llvm.tsv" \
  "$PLAYER" "${ROUTE_ARGS[@]}" > native.log 2>&1
./llvmpipe-clock > clock-after.txt
python tools/retail_workload/llvmpipe_costs.py native.log llvm.tsv clock-before.txt clock-after.txt "$SUBMIT"
```

The observer records wall spans and active CPU time for `LLVMRunPasses` and
`LLVMGetPointerToGlobal`. A JIT lookup can finalize a whole module. The analyzer
unions overlapping graphics spans and labels the unscoped remainder with a
pipeline only when every captured group in the pass names the same pipeline.
Tile processing can continue in pass finalization.

## Fixtures

For ordered materials, see the [Pixel Interlock ownership contract](../scene/pixel-interlock.md)
and the [main/candidate comparison runner](pixel-interlock-comparison.md).

```sh
python -m pytest -q tests/rendering/presentation/test_gpu_pass_timing.py tests/rendering/presentation/test_diagnose_present_stall.py
cargo test --locked --manifest-path upstream/runtime/core/engine/vulkan/Cargo.toml pass_timing::tests
AT1_VK_PASS_TIMING=1 cargo test --locked --manifest-path upstream/runtime/core/engine/vulkan/Cargo.toml \
  detailed_timing_keeps_immediate_deferred_and_cancelled_lists_distinct -- --ignored --test-threads=1
```

Use `native-map-feedback-bench` in the
[motion prefix runner](../../../tests/rendering/presentation/run_native_motion_prefix_vulkan.py)
for the six-triangle 3200×1800 signed feedback fixture. Use `--optimize
--hardware` to measure a physical Vulkan adapter; check the device line.
Compare the same fixture source on both production revisions (apply the
test-only benchmark commit to the baseline), with the SDK built from the
corresponding production revision and separate object directories.

The original mixed workload is `initial_z=0`. The two controls fix every
triangle at Z=450: `initial_z=450` admits them all at equal depth, while
`initial_z=451` rejects them all. For each input compare all three plane
hashes and the five warmed, per-submission GPU timestamps in
`MAP_FEEDBACK_QUEUE`. The benchmark runs the per-draw reference, portable
gather/fold and the selected ordered route, rotating route and input order.
Every repeat must match the reference RGBA8/R32/D32. A missing route reports
an explicit capability skip; when Interlock initialization omits the gather
pipeline, run `AT1_VK_PIXEL_INTERLOCK=0` for that control and `1` for the
ordered case. The runner preserves this flag. Ordered local read remains
preferred when supported and is reported as its own route.

Each `MAP_FEEDBACK` row reports actual passes, draws, copies, fold pixels,
storage Interlock draws and local-read passes for its submission. The runner
rejects an ordered timing without an executed ordered witness. Match both
`route` and `initial_z` across revisions; different visibility inputs are
separate controls. The first sample is reported separately from the five
warm samples. Reference drawing and plane readbacks are separate submissions.
Queue time includes the normal clear; `record_ms` and `complete_ms` are host
spans. `timing=software-or-unknown` never establishes physical GPU performance.
Use llvmpipe to verify pixels, not to infer the Radeon speedup.
[Original captures and fixture measurements](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/rendering/presentation/gpu-pass-timing.md).

### WSI host admission and Present

Use `AT1_VK_WSI_TIMING=1` on a short normal-exit run (independent of GPU query
timing). Keep `AT1_VK_TRACE=0` for cadence measurements: direct trace logging
can perturb the result.

```sh
python tools/diagnose_present_stall.py player.log --wsi-only --limit 8
```

The bounded journal records up to 65,536 admission attempts per surface,
then reports overflow at surface teardown. It uses the existing surface lock,
adds no GPU wait/query, and changes no admission decisions. Each reached stage
has host-clock elapsed nanoseconds: timeline admission, maintenance presentation
fence admission (status check, optional wait and reset), and actual
`vkAcquireNextImageKHR`. A normal Present is paired to the same acquired lease,
with its native submission and driver-call wall duration/result. Unreached
stages and discarded leases are not zeros or successful presentations.
Precondition/lock/recovery failures before slot admission are not covered.
These durations are not GPU busy time or physical display latency, and cannot
be summed across attempts as the frame interval. Journals with overflow,
missing footer or inconsistent records are rejected by the summarizer.
