# PR #372: regression repair and measured limits

## Scope

The requested target is a twofold improvement over `main` for the whole game,
including required source-frame processing, interpolation and transitions.
The measurements below are renderer workloads. They do not establish that
whole-game target or reproduce the reported Viola → world map → Karulu route.

Controls are pinned to:

| Side | Revision |
|---|---|
| `main` | `ec19a87d10bda4c4192d66a06d89f1c8a216d92c` |
| PR before these repairs | `1a24572770020c498e78233f5b15a3482be65fa2` |
| Repaired production sources | `b2485e4d24106a3dbf3b5e1410f63af5a987b54c` |

Later commits in this continuation refine the test fixtures and this report;
the measured production sources are those of the candidate revision above.
Build manifests identify every compiled source and dependency separately.

The repair branch incorporates that `main`, including #381. The test machine
has no hardware Vulkan adapter. Measurements use Mesa 25.0.7 llvmpipe,
LLVM 19.1.7, four driver workers, Clang 19 and Rust 1.93. Comparisons use
identical inputs and source-matched Vulkan libraries. Work is never omitted
to obtain a faster timing.

## Repairs and their observable effect

| Boundary | Defect | Change |
|---|---|---|
| New Vulkan descriptor bindings | A second weak cache scanned all live descriptor combinations every 64 creations. Its cost increased with the retained source backlog. | Remove that duplicate cache. Existing C++ owners retain reusable descriptors; Vulkan retains their resources and reuses only retired native sets. |
| Source World publication | Admission scanned the live publication list twice. The first bounded-index repair avoided the scan but introduced frequent large-object allocation. | Return a `WorldInstance` to a bounded idle pool only after its last reader releases it. Acquisition does not search the source backlog. Resource generations prevent retired publications from returning to the pool. |
| Repeated prepared geometry | Four-way probation buckets permanently rejected some recurring meshes even when the complete working set fit the 1,024-entry budget. Missing meshes broke contiguous draw runs and republished vertices. | Share the existing observation capacity through a FIFO with an intrusive hash index. Cold streams still use GPU preparation, and repetitions within one recording do not count as recurrence. |
| Model program and camera observation | Parts of one immutable model allocated identical 640-byte program blocks. Camera-only publication also invalidated camera-independent local preparation. | Share the immutable program owner and invalidate only the observed camera inputs for ordinary non-particle draws. Particle preparation still invalidates when its camera changes. |
| Effect reuse probes and recording | Several consumers of one output sampled the same effect separately and could observe different publications at the same timestamp. | Keep one effect observation in the output execution. A later output creates a fresh observation, including at the same game time. |
| First demand for R32 depth | A canceled first reader could leave an allocated image with unsubmitted initialization or missing clear/export contents. | The depth owner retains the initialization receipt and the virtual state required to repeat the first materialization in another recording. |
| Vulkan CI | Declaration tests still called a removed cache API; fixture build errors hid the compiler diagnostics. | Exercise the canonical declaration owner and preserve Cargo's rendered diagnostics. |

The source queue, required source frames, interpolation rate, frame cap and
image-quality settings are unchanged. Cache eviction removes a cache lease;
it does not release an object still owned by an older source or a GPU command.

## Completed-frame measurements

All 27 processes in the three rotating-order rounds passed their pixel and
submitted-vertex gates. Rigid cases contribute 72 measured frames per side;
dense contributes 24 completed batches of four frames per side. The table
reports milliseconds per frame, median with p95 in parentheses.

| Workload, unrestricted CPU affinity | `main` | Old PR | Candidate |
|---|---:|---:|---:|
| Rigid, recurring camera | 125.535 (142.476) | 125.019 (163.148) | 125.561 (170.685) |
| Rigid, fresh camera every frame | 134.410 (165.033) | 112.552 (168.846) | 129.361 (171.646) |
| Dense World | 139.876 (178.676) | 176.801 (183.719) | 176.521 (252.545) |

The unrestricted dense result is approximately 26% slower than `main` and
cannot be presented as a completed regression fix. A concrete follow-up
repeated **only dense**, with the same binaries and inputs, on CPUs 0–4 and
the same four llvmpipe workers. Those are five distinct visible core IDs in
one guest package. Physical host topology and CPU quota are not exposed.
All nine follow-up processes passed their pixel gates.

| Dense with CPU affinity 0–4 | `main` | Old PR | Candidate |
|---|---:|---:|---:|
| Completed frame, median (p95), ms | 175.352 (256.882) | 171.788 (180.097) | 174.305 (194.444) |
| Whole child process CPU, median, s | 38.655 | 34.255 | 34.382 |

The 26% gap does not reproduce under the fixed affinity. The candidate's
completed-frame median is then approximately at `main` cost. Both series
remain evidence; the sensitivity to placement prevents a precise general
speedup claim from this environment.

The narrower recording-thread clock shows why it is insufficient:

| Recording-thread CPU, unrestricted, median ms | `main` | Old PR | Candidate |
|---|---:|---:|---:|
| Recurring camera | 0.873 | 0.950 | 0.985 |
| Fresh camera | 4.356 | 1.008 | 0.931 |
| Dense World | 0.529 | 0.980 | 0.400 |

For fresh cameras, the candidate records over four times faster than `main`,
but complete-frame time improves only slightly in that series. Warmed process
CPU through the fence is 503.392 / 422.467 / 495.071 ms per frame
(`main` / old PR / candidate). For recurring cameras it is
484.129 / 481.409 / 484.995 ms. Dense has no separate warmed process clock;
its whole-child CPU includes initialization, validation images, warmup and
teardown. In the unrestricted series that median is
28.628 / 34.002 / 34.737 seconds.

The deterministic work reduction is stronger than the timing conclusion:
all 72 candidate recurring-camera frames, like `main`, execute 24,576 vertices
in two draws with no prepared-vertex uploads or new pages. The old PR still
uploads up to about 1.57 MB and fragments the roster into two to four draws.
No twofold complete-renderer or whole-game improvement was demonstrated.

A separate four-frame attribution run compared **the final candidate** with
`main` on the same CPUs 0–4. Both recorded 20 scopes with no dropped scopes:
eight attachment-clear scopes, four resident World passes, four graphics
scopes and four visibility dispatches. Both executed 3,072 vertex,
137,625,600 fragment and 256 compute invocations. The fixture counted 256
draws, four passes and four dispatches, with no color or depth copies. The
actual shaders matched: `world_indirect_field.vert`,
`raster_pc_dual_d32_stock.frag` and `world_indirect.comp`.
Instrumented durations are not included in the speed tables.

## Descriptor backlog

The production C++ API workload retains 64 descriptors per source generation,
admits 16,384 new descriptors per measured round and measures nine rounds per
process. Three alternating process orders were run. Values are the median of
the three process medians, in milliseconds of calling-thread CPU time.

| Retained source generations | `main` | Old PR | Repaired Vulkan | Improvement over old PR |
|---:|---:|---:|---:|---:|
| 68 | 8.456 | 31.050 | 6.490 | 4.78× |
| 530 | 11.075 | 148.352 | 10.780 | 13.76× |

Every run checked live resource counts and final retirement. The 530-generation
result is approximately at `main` cost. These ratios describe descriptor
admission, not frames per second or whole-process CPU cost.

The executable workload is
[`descriptor_queue_bench.cpp`](../../tests/rendering/source_memory/descriptor_queue_bench.cpp).

## Retained source publication

Four balanced process orders compare `main`, the old PR, the rejected
eight-live-object index and the final idle pool. Each process submits 2,000
measured source publications while retaining 68 or 530 independent source
leases. It then renders oldest/newest/oldest and checks the corresponding
RGBA/D32. All 32 processes pass that delayed-reader oracle.

The rejected live index is a historical diagnostic build identified by its
saved dependency manifest, not an additional release revision. The recipe
below reconstructs the pinned `main`, old PR and final candidate controls.

Queue-call p95 values below are medians of the four process p95 values,
in microseconds:

| Retained sources | `main` | Old PR | Rejected live index | Final idle pool |
|---:|---:|---:|---:|---:|
| 68 | 1.262 | 1.309 | 5.136 | 1.291 |
| 530 | 2.203 | 2.735 | 5.176 | 1.484 |

At 530 retained sources, the final queue-call mean is 1.074 µs against
1.723 µs on `main`. At 68, p95 remains approximately at `main` cost;
the process ranges overlap. The discarded bounded-live-index implementation
had a persistent allocation tail that the last-reader pool removes.

This workload also measures process CPU through command submission and fence
completion. That wider measurement is 26.52 → 27.41 µs/source at 68 and
27.50 → 28.54 µs/source at 530 (`main` → final), with substantial process
variation. The publication loop does not rasterize every held source; the
delayed pixel oracle is outside the timed interval. These results prove the
admission and lifetime behavior, not a whole-renderer throughput improvement.
See [`native_publication_backlog_bench.cpp`](../../tests/rendering/materials/native_publication_backlog_bench.cpp).

## Correctness evidence

The tests execute production publication, command recording and Vulkan work;
route assertions supplement pixel checks.

| Case | Evidence |
|---|---|
| Shared World program | Four parts over four camera publications upload four 640-byte blocks, rather than sixteen. CT24/CT32 pass the independent color/depth oracle: RGB tolerance is one code value; alpha and flat D32 are exact. |
| Delayed geometry readers | Hold older and canceled publications across 530 later publications; render oldest/newest/oldest and pass the same independent color/depth oracle after resource replacement and retirement. |
| Last-reader recycling | Release publications on another thread, retain at most eight idle instances, prevent an old weak publication from becoming live again, reject retired resource returns and destroy a state while old readers still exist. The color/depth oracle observes the replacement coefficients after reuse. |
| Prepared geometry cohorts | All 384 mesh/camera keys are admitted on their second complete observation. Each 128-mesh phase remains one draw; measured warm returns upload no vertices and seal no pages. Existing order, duplicate, cancellation, replacement and 32 MiB pressure checks pass. |
| Effect observation | Two reuse probes and recording make three requests but one numerical evaluation. Publication changes between consumers do not alter that output; the next output observes the change. Existing camera, fade, clipping, alpha and lifetime cases also pass. |
| First R32 materialization | Cancel both sealed and unsealed first recordings, then retry in another encoder. Also cancel a late raw-depth reader after D32 was already submitted. Reuse the allocation and compare exact RGBA/R32/D32, including an independent raw scalar and fractional D32. |
| R32 negative control | Removing only the saved-state restoration and retry flag makes the same late-reader pixel oracle fail. The mutant has the same remaining production objects and headers; the failure is an incorrect raw plane, not a validation-layer error. |
| Existing depth ownership | Raw-depth work, output-depth ownership and source-seed receipt cases pass with validation enabled. |

The first-materialization repair is not a general transaction mechanism for
canceling every later raw-depth export from an already resident image.

Backend validation passed 31 non-WSI cases, the separate detailed-timing case,
and the Vulkan 1.3 and 1.4 WSI cases without swapchain maintenance: 34 of 35
cases. `wsi::tests::native_wsi_acquire_present_discard_and_resize` terminates
with SIGSEGV on both the pinned `main` and the candidate with this software
driver and validation stack. Its cause is not established by this work.

GitHub CI passed on the published code head
`3056453ec25c9845e24dbacc7857fed33fccbcfc`, without reruns:
[repository hygiene](https://github.com/Xipong/ArTonelico-NativeRemaster/actions/runs/48780339028),
[Windows source compilation](https://github.com/Xipong/ArTonelico-NativeRemaster/actions/runs/48780338965)
and [native runtime components](https://github.com/Xipong/ArTonelico-NativeRemaster/actions/runs/48780339151).
The latter includes all seven selected jobs, with World/motion pixels and
prepared geometry/failure recovery passing. Subsequent commits add the
comparison reporter's optional CPU affinity and documentation; they do not
change the measured renderer production code.

## Measurement boundaries

The rigid camera-cycle workload originally exposed persistent extra work:
`main` used two prepared draws with no new prepared-vertex uploads, while the
old PR repeatedly split the same roster and uploaded rows again. A separate
diagnostic found only 372 of the 384 recurring mesh/camera keys admitted after
19 recordings, despite remaining below the shared 32 MiB CPU/GPU budget.
The original test warmed each mesh twice consecutively and concealed this
interference. It now observes complete 128-mesh frames before the camera
returns.

The initial eight-object live index was rejected because of the allocation
tail shown in the publication table. Bounding lookup alone was insufficient;
the final pool returns actually released objects instead of discarding their
reuse owners. Exploratory one-pair GPU timings are excluded from the result
tables; the complete rotating-order series and affinity follow-up are retained.

The user's previously supplied memory card is available for a future route
replay. Full installed game resources are not present in this checkout or
the available validation inputs. The card's intended slot and route input
have not been validated. Follow the
[PLAYER comparison contract](native-player-baseline.md) once those inputs
are available. Keep source-ready-to-present latency, queue depth, successful
presents, process CPU, route progress and pixels in the final game comparison.

## Reproduce the renderer comparison

Run on Linux with Python 3.12+, Clang 19, Rust 1.93, glslangValidator, spirv-val and a Vulkan 1.3+ driver. The measured adapter was Mesa 25.0.7 llvmpipe with LLVM 19.1.7 and four driver workers. Point `VK_DRIVER_FILES` at the intended ICD and retain the same device, compiler and worker count for all sides. Hardware timings need a separate run and must not be mixed with these software timings.

Run these commands from the [original report revision](https://github.com/Xipong/ArTonelico-NativeRemaster/commit/402fce34510433a6bb857fdf61c2c498edc41568). It includes the comparison adapter and the same production sources as the repaired revision above. The [current renderer checks](portable-validation.md#итерация-рендера-без-игры) use the active API directly. Keep generated inputs, SDKs, objects and logs in a fresh directory outside the checkout.

```bash
candidate=$(git rev-parse --show-toplevel)
test "$(git -C "$candidate" rev-parse HEAD)" = 402fce34510433a6bb857fdf61c2c498edc41568 || exit 1
presentation="$candidate/tests/rendering/presentation"
validation=/absolute/path/to/pr372-validation
mkdir -p "$validation"
git worktree add --detach "$validation/main" ec19a87d10bda4c4192d66a06d89f1c8a216d92c
git worktree add --detach "$validation/pr372" 1a24572770020c498e78233f5b15a3482be65fa2

python -B "$presentation/make_renderer_comparison_fixture.py" \
  --base-source "$candidate" --output "$validation/common"

for side in main pr372 candidate; do
  source_tree="$validation/$side"
  if [ "$side" = candidate ]; then source_tree="$candidate"; fi
  python -B "$candidate/tools/build_vulkan.py" \
    --project "$source_tree" --target-dir "$validation/cargo-$side" \
    --sdk "$validation/sdk-$side" --jobs 4
  for workload in rigid dense; do
    AT1_LINUX_VULKAN_ROOT="$validation/sdk-$side" \
      python -B "$presentation/build_native_recording_bench.py" \
      --source-root "$source_tree" --fixture-root "$validation/common" \
      --objects "$validation/objects" --output "$validation/$side-$workload" \
      --workload "$workload" --compiler clang++ --build-jobs 4
  done
done

python - "$validation" <<'PY'
import json
from pathlib import Path
import sys
root = Path(sys.argv[1])
binaries = {
    side: {kind: str(root / f'{side}-{kind}' / 'recording-bench')
           for kind in ('rigid', 'dense')}
    for side in ('main', 'pr372', 'candidate')
}
(root / 'binaries.json').write_text(json.dumps(binaries, indent=2) + '\n')
PY

# Finish every build and other benchmark before starting this serial comparison.
python -B "$presentation/compare_renderer_receipts.py" \
  --binaries "$validation/binaries.json" --output "$validation/comparison" \
  --rounds 3 --rigid-samples 24 --rigid-warmup 8 --meshes 128 \
  --dense-batches 8 --dense-warmup 2 --dense-instances 128 \
  --case rigid-cycle --case rigid-stream --case dense
```

The JSON input maps side names to absolute `rigid` and `dense` binary paths. The reporter rotates process order between rounds, runs one process at a time, requires the same adapter identity and compares pixel receipts before accepting a result. It writes every raw child log, binary SHA-256, per-frame measurements, process resource usage and aggregate distributions to `comparison/report.json`.

The focused affinity follow-up used the same `binaries.json`:

```bash
python -B "$presentation/compare_renderer_receipts.py" \
  --binaries "$validation/binaries.json" --output "$validation/comparison-dense-affinity" \
  --rounds 3 --dense-batches 8 --dense-warmup 2 --dense-instances 128 \
  --cpu-affinity 0,1,2,3,4 --case dense
```

Choose an allowed core set for the machine actually used and keep it identical
for all sides. The reporter records the effective affinity; the explicit
0–4 selection above describes this guest, not every host's topology.

The fixture generator starts with `tests/` from exactly `ec19a87d10bda4c4192d66a06d89f1c8a216d92c`. It adapts the main field/PR accessor spellings for program state and output-owned depth, adds the all-source vertex observer, and installs the single checked-in rigid driver. Its `fixture-manifest.json` records every file digest and all five changed files. Build staging resolves relative production includes against each selected source tree. Each binary manifest records the shader SDK receipt, production object hashes and their full dependency hashes; no foreign production headers were observed in the six measured manifests.

Rigid input is 128 meshes × 32 quads = 8,192 triangles / 24,576 vertices per source frame at 1280×960. Every timed frame changes its visible backdrop and republishes every object; camera charts either revisit three phases (`cycle`) or advance to a fresh phase (`stream`). The independent general Model route checks exact RGBA8/R32/D32 at three phases, and the timed observer requires every source triangle to execute. The dense input republishes all 128 source instances with camera motion at 2560×1440, four frames per completed batch. Its RGBA/D32 image receipt is checked across all three binaries.

`complete_ms` includes the fence. Rigid `warmed_process_cpu_ms` uses `CLOCK_PROCESS_CPUTIME_ID`, including driver workers, and excludes initialization, pixel checks and warmup. `record_thread_cpu_ms` measures only the recording thread. `whole_child_process_cpu_s` uses `RUSAGE_CHILDREN` user+system deltas and includes initialization, pixel checks, warmup and teardown; dense has no isolated warmed process CPU clock. Do not compare whole-child CPU seconds as if they were per-frame milliseconds.

This is source publication through Vulkan completion on a software GPU. It contains no retail game simulation, display/WSI or physical presentation. It does not establish a twofold whole-game speedup or predict RX 6800 XT performance. The fresh source checkout contains the boot ELF and fonts, and a user-provided save card is available locally. Full installed game resources are still missing; the save slot and input sequence for Viola → world map → Karulu have not been verified.

## Reproduce descriptor and publication admission

After preparing the three SDKs and common fixture above, build the additional
workloads from the same source trees:

```bash
for side in main pr372 candidate; do
  source_tree="$validation/$side"
  if [ "$side" = candidate ]; then source_tree="$candidate"; fi
  sdk="$validation/sdk-$side"
  AT1_LINUX_VULKAN_ROOT="$sdk" \
    python -B "$presentation/build_native_recording_bench.py" \
    --source-root "$source_tree" --fixture-root "$validation/common" \
    --objects "$validation/objects" --output "$validation/$side-publication-backlog" \
    --workload publication-backlog --compiler clang++ --build-jobs 4
  clang++ -std=c++20 -O2 -pthread -I"$sdk/include" \
    "$candidate/tests/rendering/source_memory/descriptor_queue_bench.cpp" \
    "$sdk/lib/libat1_vulkan.so" -Wl,-rpath,"$sdk/lib" \
    -o "$validation/$side-descriptor-queue"
done

mkdir -p "$validation/admission-logs"
round=0
# Finish builds and all other benchmarks before this serial loop.
for order in "main pr372 candidate" "pr372 candidate main" "candidate main pr372"; do
  round=$((round + 1))
  for retained in 68 530; do
    for side in $order; do
      env -u AT1_VK_VALIDATION -u AT1_VK_PASS_TIMING \
        AT1_TEST_SOFTWARE_ADAPTER=1 LP_NUM_THREADS=4 PS2_TILE_THREAD=0 \
        "$validation/$side-descriptor-queue" "$retained" 256 \
        > "$validation/admission-logs/descriptor-$round-$retained-$side.json" \
        2> "$validation/admission-logs/descriptor-$round-$retained-$side.stderr"
      env -u AT1_VK_VALIDATION -u AT1_VK_PASS_TIMING \
        AT1_TEST_SOFTWARE_ADAPTER=1 LP_NUM_THREADS=4 PS2_TILE_THREAD=0 \
        "$validation/$side-publication-backlog/recording-bench" "$retained" 2000 \
        > "$validation/admission-logs/publication-$round-$retained-$side.log" 2>&1
    done
  done
done
```

For descriptor admission, aggregate process `thread_cpu_median_us` by their
median and divide by 1,000 for milliseconds. For publication, take the median
of process `p95_ns` and divide by 1,000 for microseconds; aggregate means and
process CPU/source separately. This recipe repeats the three committed
controls, not the historical four-way diagnostic with the rejected live index.
