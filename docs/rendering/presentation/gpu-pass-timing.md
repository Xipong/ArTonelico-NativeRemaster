# Detailed native Vulkan timestamps (PR #344 follow-up)

Base: `2be792021e33b8239af1bfc194f3ab5db22e0628`.

## Capture contract

`AT1_VK_PASS_TIMING=1` enables the independent per-command-list profiler. Without it there are no query pools, timestamp commands, or detailed logs. The existing `AT1_VK_QUEUE_TIMING` stays independently optional; only that existing option changes the acquire semaphore wait scope. Do not set `AT1_VK_GPU_PROFILE=1` for cache comparisons: the existing cache code disables persistent pipeline cache in that mode.

Set `AT1_VK_PASS_INVOCATIONS=1` alongside pass timing for a separate workload-count run. On an adapter with Vulkan pipeline statistics, each measured graphics run or dispatch can report vertex, fragment and compute shader invocation counts. Match `[at1-gpu-invocations]` records by submission, list and scope. The JSON scope includes `invocations` when the query has a result. Reads use the existing completion proof. Pipeline statistics can affect tile scheduling and driver specialization, so capture ordinary performance separately. Counts are invocations and have no time unit.

* `render_pass`: envelope around each native dynamic rendering instance (including load/store and clear rectangles); `graphics`: consecutive draws with the same bound graphics pipeline inside that pass, including indirect draws. `pass` is local to the command list. Dynamic material variants sharing a Vulkan pipeline are not separate PSOs.
* `compute`: each actual dispatch, even if the same pipeline remains bound. `transfer`: fill, buffer/image copies and direct device upload copies. Pipeline groups include the actual compiled vertex/fragment or compute source filenames alongside the creation label (or the pipeline kind when unnamed). A missing fragment stage is shown as `fs=-`; the raw handle is meaningful **only within a single device/run**, not across cold/warm runs.
* `source-scene`: original source encoder (`submit_until` / `hw::scene_encode`), `visual-picture`: deferred output recording, `device-upload`: direct staged upload work. Other encoders appear as `unclassified`. CPU-only `scene_prepare`, `scene_plan_until`, `upload_data` host work and pipeline creation cannot be measured with GPU timestamps; use existing `source-plan`/`host-encode` CPU traces and `AT1_VK_TRACE=1` in a separate run. GPU dispatches and copies produced by these stages are measured here.
* The pair is TOP_OF_PIPE → BOTTOM_OF_PIPE; this is a GPU interval, **not an exclusive execution counter**. Passes contain pipeline groups, and independent pipeline work can overlap. Do not add their elapsed times to derive queue cost, subtract their sum from Present time, or equate them to shader execution/compilation time. Existing barriers and waits outside the scopes, WSI, command recording and host compilation remain separate. Timestamp commands themselves may perturb scheduling; use a detail-off A/B control.
* Query reset precedes the first measured operation, outside rendering. Immediate and deferred replay use the same hooks; canceled lists never enter the journal. Submission index and real command-buffer ordinal are assigned only after a successful submit. Query results are read only after the existing published timeline completion proof, with `TYPE_64 | WITH_AVAILABILITY`, never `WAIT` or a new fence/idle/timeline wait. Final reporting uses the existing device-release drain. Bounded opportunistic readback may run on the submit owner when the pending journal fills; no additional completion queries or per-scope log I/O in the hot loop.
* `AT1_VK_PASS_QUERIES` (even, default 8192; max 65536) limits one command list. Deferred lists allocate at most two queries per entry. `AT1_VK_PASS_MAX_SCOPES` (default 500000, max 2000000) bounds retained scope metadata. `AT1_VK_PASS_FROM_SUBMIT` / `AT1_VK_PASS_TO_SUBMIT` bound which submitted lists are retained; recording still instruments earlier lists because their true index is not known at author time. The pending queue is capped at 128 lists. Dropped, skipped, pending and unavailable samples are explicit; missing durations are `null`, never zero. Empty uninstrumented/prologue/tail lists produce no scope rows.
* One complete journal per log/device. A device reset can reuse indices: the analyzer rejects multiple journals rather than inventing joins. Normal shutdown is needed for the footer. `complete` means no known losses inside the captured journal, not that every Vulkan operation was instrumented.

## Apply and verify

```sh
git switch -c gpu-pass-timing 2be792021e33b8239af1bfc194f3ab5db22e0628
git apply --check --unidiff-zero /path/at1-gpu-pass-timing.patch
git apply --unidiff-zero /path/at1-gpu-pass-timing.patch
python -m pytest -q tests/rendering/presentation/test_gpu_pass_timing.py tests/rendering/presentation/test_diagnose_present_stall.py
cargo test --locked --manifest-path upstream/runtime/engine/vulkan/Cargo.toml pass_timing::tests
AT1_VK_PASS_TIMING=1 cargo test --locked --manifest-path upstream/runtime/engine/vulkan/Cargo.toml detailed_timing_keeps_immediate_deferred_and_cancelled_lists_distinct -- --ignored --test-threads=1
```

Run the existing native geometry/rendering and pixel comparison tests with profiling disabled and then enabled. Compare the original 150 game checkpoint hashes and input tape, plus separate exact pixel-capture runs (do not mix capture/readback with the timing runs). The detailed integration test above uses a test-only existing completion wait to verify both output bytes and submission association. Production code adds no GPU wait.

## RX 6800 XT: native Linux/RADV

Use a native GPU host, not llvmpipe or an unverified WSL virtual GPU. Build the patched native PLAYER with the normal project build pipeline. The existing retail workload build helper accepts a **committed** revision and generated source tree:

```sh
git add upstream/runtime/engine/vulkan/src upstream/runtime/runtime/src/render/gpu/gpu.cpp tools/diagnose_present_stall.py tools/gpu_pass_timing.py tests/rendering/presentation/test_gpu_pass_timing.py docs/rendering/presentation/gpu-pass-timing.md
git commit -m 'Add opt-in Vulkan pass timestamp diagnostics'
python tools/retail_workload/build.py --revision "$(git rev-parse HEAD)" --generated "$GENERATED" --out run/detail
vulkaninfo --summary
```

Use the exact original private QA card and state/press sequence for each scenario; the PR body identifies the Viola→map target at EE 1971 but does not publish the actual input tape. Do not invent a sequence. Use two different scenario roots for map exit and battle entry. This example takes the source route as a shell array, using the existing native `--press frame:button:duration` syntax. Set `ROUTE` and `FRAMES` to the verified original route. Use an ordinary visible window and identical audio, interpolation and display settings for both runs.

```bash
set -euo pipefail
PLAYER=$(realpath run/detail/ps2run)
GAME_DATA=$(realpath "$GAME_DATA")
CARD=$(realpath "$QA_CARD")
# Required: set STATE to the paired QA state if applicable, or omit it.
# Set SCENARIO to viola-exit or battle-entry; set FRAMES and ROUTE from the original tape.
# Example syntax only: ROUTE=(--press FRAME:BUTTON:DURATION ...)
: "${SCENARIO:?}" "${FRAMES:?}" "${QA_CARD:?}" "${GAME_DATA:?}"
# Define ROUTE=(...) before running this block; an empty tape is not an equivalent test.
declare -p ROUTE >/dev/null
ROOT=$(realpath -m "run/rx6800xt/$SCENARIO")
mkdir -p "$ROOT"
for d in cold warm; do
  mkdir "$ROOT/$d"
  mkdir "$ROOT/$d/user"
  cp "$CARD" "$ROOT/$d/user/card.ps2"
done
mkdir "$ROOT/cold/mesa"
COMMON=("$GAME_DATA" --window --frames "$FRAMES" --rtc 1660000000 "${ROUTE[@]}")
# Use a read-only paired resume state; do not overwrite the original save.
if [[ -n ${STATE:-} ]]; then COMMON+=(--load-state "$(realpath "$STATE")"); fi
unset AT1_TEST_SOFTWARE_ADAPTER VK_DRIVER_FILES VK_ICD_FILENAMES MESA_SHADER_CACHE_DISABLE AT1_VK_GPU_PROFILE
export AT1_VISUAL_TIMING=1 AT1_SOURCE_ACK_ROUTE=1 AT1_VK_PASS_TIMING=1 AT1_VK_QUEUE_TIMING=0
export PS2_WINDOW_WIDTH=2560 PS2_WINDOW_HEIGHT=1440 PS2_FULLSCREEN=0 PS2_FRAME_LATENCY=0
# Supply the same project INI/settings and the exact fixed cap/renderer choices
# as the control replay (QHD, render 100%, FIFO, cap 60, interpolation off recommended).
run_route() {
  local mode=$1 cache_mode=$2
  local dest="$ROOT/$mode"
  (cd "$dest"; AT1_VK_PIPELINE_CACHE="$cache_mode" XDG_CACHE_HOME="$dest/mesa" MESA_SHADER_CACHE_DIR="$dest/mesa" \
   "$PLAYER" "${COMMON[@]}" --user-data "$dest/user" --memcard "$dest/user/card.ps2" --record "$dest/guest.inputs" \
   > "$dest/native.log" 2>&1)
}
run_route cold record
# A successful exit must have written the seed. Verify the cache log/adapter.
find "$ROOT/cold/user" -name native-vulkan-pipeline-cache.bin -print
grep -E 'at1-vulkan-cache|at1-gpu-pass.*(begin|end)|Radeon|RADV|llvmpipe' "$ROOT/cold/native.log" | tail -20
cp -a "$ROOT/cold/mesa" "$ROOT/warm/mesa"
cp "$ROOT/cold/user/native-vulkan-pipeline-cache.bin" "$ROOT/warm/user/native-vulkan-pipeline-cache.bin"
run_route warm replay
```

If the native installation resolves the cache file in a different path, use the actual path reported by `find` and the corresponding relative path in the warm isolated user directory. The warm run must report nonzero verified seed bytes, and must use the same RADV device/driver. For the Mesa-only reproduction of #344, keep `AT1_VK_PIPELINE_CACHE=off` in both runs and change only Mesa cache contents. For a Vulkan-pipeline-cache-only experiment, use identical copies of the Mesa cache in both runs and vary `record` vs `replay`. Do not mix the two experiments when attributing a speedup.

For Windows, use the physical AMD Vulkan driver and the same public PLAYER build, with two copied isolated QA user-data directories. See commands in the accompanying `RX6800XT-run.md`. Driver cache is not controlled by `MESA_SHADER_CACHE_DIR` on Windows. The project's own `record`/`replay` modes can be controlled independently; an AMD Software shader cache reset is required for a separate driver-cold test. Do not delete the live profile or original memory card.

## Signed World feedback fixture at 3200×1800

The `native-map-feedback-bench` fixture renders six overlapping HiP triangles with a PSMT4 palette, CT24 color, Z16 and alpha-fail color writes. It exercises portable tiled gather/fold with an independently authoritative integer depth plane. The retail first map contains thousands of objects. Its submission timings belong in the separate PLAYER route results.

Each process rendered the same target five times. Submission 2 was the first use and submissions 6, 10, 14 and 18 reused its driver programs. The fixture fenced initialization before each sample. Each measured submission includes the clear, ordered scene materialization and all eight gather/fold pairs. Host readback follows on a separate submission. Submission 22 ran the independent snapshot implementation and compared every one of the 5,760,000 samples in each plane. Each child process used a new private cache directory.

The table gives Vulkan queue timestamp spans in milliseconds on Mesa llvmpipe 25.0.7, LLVM 19.1.7, Intel Xeon Platinum 8573C, CPUs 0–8, nine llvmpipe workers. PLAYER and other profiling jobs were paused. The production rendering translation unit was compiled with `-O2 -ffp-contract=off`. This standalone A/B used main revision `9d04a170` and the stacked renderer through `2ea926db`. Main subsequently incorporated the opt-in pass profiler in `195982d9`, with identical World renderer and shader sources.

| Process | Renderer | First use #2 | Repeat #6 | Repeat #10 | Repeat #14 | Repeat #18 |
|---:|---|---:|---:|---:|---:|---:|
| 1 | Main | 5541.757 | 284.836 | 271.386 | 301.155 | 287.806 |
| 2 | Stacked | 1395.326 | 253.300 | 324.525 | 209.939 | 198.611 |
| 3 | Stacked | 1354.863 | 229.780 | 196.941 | 196.504 | 215.273 |
| 4 | Main | 5975.492 | 304.300 | 358.716 | 297.669 | 277.223 |

Median first use fell from 5758.624 to 1375.094 ms (4.19×, two processes per revision). Median repeat fell from 292.738 to 212.606 ms (1.38×, eight repeats per revision). Host preparation and command recording took 0.589 and 0.708 ms median wall time at first use, then 0.461 and 0.317 ms on the repeats. These short host spans start after authoring the test objects. The queue span and the wait for completion overlap.

The six-triangle count, eight gathers and zero per-primitive feedback copies stayed constant. Vulkan pass captures counted six full-plane image copies on main and three after adjacent inverse restore elimination. The retained seed still records the first three copies. This removes 69,120,000 bytes of image transfers per measured submission. Conservative triangle slices reduced scratch fill from 85,879,820 to 55,314,520 bytes and fold render area from 5,146,648 to 4,450,088 pixel positions. The four processes produced the following SHA-256 values for their complete planes.

| Plane | SHA-256 |
|---|---|
| RGBA8 | `0e761fc9e0754b4f0f2e7428326ca5aa3bbf3b606d372bdaf511bb023cf036b3` |
| R32 | `303d28da8cbdb68dc54e2106713ac1aaa473573df08cfe128c225f6759e80ea2` |
| D32 | `9d9506ef72281278723457c7b3ce5d0e5f0cbfce56ff42fb88881a602da8e79a` |

Use a separate build directory and the Vulkan SDK from the corresponding revision. To compare an older revision, bring over the benchmark fixture and entry point while building the production renderer from that revision. The runner's `--build-only` mode prints the binary path. With the software ICD selected, run each process in a fresh directory.

```sh
python tests/rendering/presentation/run_native_motion_prefix_vulkan.py --optimize --build-only
out=$(mktemp -d)
mkdir -m 700 "$out/runtime" "$out/mesa"
env XDG_RUNTIME_DIR="$out/runtime" XDG_CACHE_HOME="$out" MESA_SHADER_CACHE_DIR="$out/mesa" \
    AT1_TEST_SOFTWARE_ADAPTER=1 AT1_VK_QUEUE_TIMING=1 PS2_TILE_THREAD=0 LP_NUM_THREADS=9 \
    taskset -c 0-8 "$AGENT_OBJ_DIR/native-motion-prefix" native-map-feedback-bench >"$out/measurement.log" 2>&1
```

## Analyze

```sh
python tools/diagnose_present_stall.py "$ROOT/cold/native.log" --gpu-passes --rank-by gap --from-source 1875 --to-source 2120 --lookback-submissions 32 --limit 8 > "$ROOT/cold/stalls.json"
python tools/diagnose_present_stall.py "$ROOT/warm/native.log" --gpu-passes --rank-by gap --from-source 1875 --to-source 2120 --lookback-submissions 32 --limit 8 > "$ROOT/warm/stalls.json"
python tools/diagnose_present_stall.py "$ROOT/cold/native.log" --gpu-passes-only --limit 20 > "$ROOT/cold/gpu.json"
# Exact submission only, including source-side submits not joined to Present:
python tools/diagnose_present_stall.py "$ROOT/cold/native.log" --gpu-passes-only --submission 3449
```

Use the actual submission IDs in each run, not 3449 as a Radeon constant. Look for large `render_pass`, then its `graphics` scopes with the same `list`/`pass_id`; examine source-scene compute/transfer in earlier submissions. Match cold/warm by source tick and labels, not raw handles or equal submission IDs. A long host gap with short exact GPU scopes still can be earlier GPU work, host recording/pipeline creation, or WSI; don't claim proof of compilation from timestamps. Repeat with `AT1_VK_PASS_TIMING=0` and (in a separate run) the old queue timing mode to quantify instrumentation overhead. Use `--gpu-passes-only` to inspect work without visible source receipts. Run both scenarios with the same input/checkpoint witness and reject mismatches.

### Measuring LLVM inside llvmpipe submissions

On Linux with Mesa linked against LLVM 19.1, the QA observer records real calls to
`LLVMRunPasses` and `LLVMGetPointerToGlobal`, their monotonic intervals and
active time on the calling thread. The pass runner labels the first function
in its module. The pointer lookup labels the requested JIT symbol. A lookup
can finalize an entire module. Neither label measures shader instructions.

```sh
cc -std=c11 -O2 -fPIC -shared tools/retail_workload/llvmpipe_llvm_probe.c -o libllvmprobe.so -ldl -pthread
cc -std=c11 -O2 tools/retail_workload/llvmpipe_clock.c -lvulkan -o llvmpipe-clock
# Set VK_DRIVER_FILES to the llvmpipe ICD. Use identical WSI and replay settings for both runs.
./llvmpipe-clock > clock-before.txt
AT1_VK_PASS_TIMING=1 AT1_VK_QUEUE_TIMING=1 AT1_VISUAL_TIMING=1 \
  LD_PRELOAD="$PWD/libllvmprobe.so" AT1_LLVM_COST_FILE="$PWD/llvm.tsv" \
  "$PLAYER" "${ROUTE_ARGS[@]}" > native.log 2>&1
./llvmpipe-clock > clock-after.txt
python tools/retail_workload/llvmpipe_costs.py native.log llvm.tsv clock-before.txt clock-after.txt "$SUBMIT"
```

The JSON reports each PSO by its actual handle within that run, along with
the pass envelope left after graphics scopes. On a tiled software backend,
rendering can execute during pass finalization. A residual gets a PSO label
only if every captured graphics group in the pass names that same pipeline.
Groups can overlap. The per-submission union counts overlapping spans once.
LLVM wall overlap is a subset of those spans. Only fully enclosed calls
contribute active CPU time, which can accrue concurrently on multiple threads.
Use separate runs without the observer or detailed timestamps for acceptance timing.

`tools/compare_visual_timing.py` reports `gpu_work_per_successful_present`
for both recordings. It sums the timestamped work on the graphics queue after
the previous successful Present submission through the current one. This
includes source uploads, intervening draws and submissions for failed
presents. The first interval starts at submission 1 when output 1 is present.
A source range filters the resulting intervals after accounting for their
predecessors. The report gives percentiles and the submission range of the
largest complete interval. Missing timestamps increment `incomplete_intervals`.
For a frame budget require complete coverage. Compare the Present gap separately
to see host and presentation stalls. Queue work after the last successful
Present belongs to the whole-run total.

Use `compare_visual_timing.py --require-complete-gpu-work` for a budget comparison.
It writes the report but exits nonzero if either selected window lacks complete
queue timestamps through its successful Presents. The report joins
`[visual-gpu-submit]` to the Present by output, submission, epoch and visual time
and counts reused, not-reused and unknown scenes. A not-reused receipt alone
is not evidence that a specific world object or pass rasterized at the target size.
