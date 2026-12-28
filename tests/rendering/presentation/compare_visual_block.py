#!/usr/bin/env python3
"""Compare Field + moving World through optional final composition, using identical inputs and byte-exact output checks."""
import argparse
import hashlib
import json
import math
import os
import re
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
HARNESS = HERE / "visual_block_bench.cpp"
sys.path.insert(0, str(HERE.parents[2] / "tools"))
from build_vulkan import fixture_library_digest
sys.path.insert(0, str(HERE.parents[1]))
from native_fixture_build import compile_objects
from native_renderer_sources import painter_boundary, painter_support_sources


def runtime_tree(root):
    # The baseline may predate extraction. Resolve each checked-out revision
    # independently so a candidate SDK or override cannot mask a mismatch.
    runtime = root / 'upstream/runtime'
    if (runtime / 'core/engine/vulkan/Cargo.lock').is_file():
        return runtime / 'core'
    if (runtime / 'engine/vulkan/Cargo.lock').is_file():
        return runtime
    raise FileNotFoundError(f'No Vulkan sources checked out under {runtime}')


def build(root, sdk, work, cxx):
    # Production owners come from the selected tree; the harness owns observers.
    R = root / 'upstream/runtime/runtime'
    G = R / 'src/render/gpu'
    core = runtime_tree(root)
    sources = [HARNESS, *painter_support_sources(root, HARNESS, painter_boundary(root, work), core=core)]
    flags = ["-std=c++20", "-O1", "-g0", "-ffp-contract=off", "-ffunction-sections",
             "-fdata-sections", "-pthread", "-UNDEBUG"]
    if "g++" in Path(cxx).stem.split("-"):
        flags.extend(["--param=ggc-min-expand=10", "--param=ggc-min-heapsize=32768"])
    includes = [work, G, R / "src", R / "include", root / "native", root / "tests",
                R.parent / "engine/include", sdk / "include"]
    if core != R.parent:
        includes.extend(core / name for name in ("engine/include", "runtime/include", "runtime/src",
                                                "runtime/src/iop", "runtime/src/ipu",
                                                "runtime/src/render", "runtime/src/render/gpu"))
    flags.extend("-I" + str(path) for path in includes)
    objects = compile_objects(sources, [cxx], flags, work, jobs=1)
    observers = re.findall(r"\b__real_(at1Vk\w+)", subprocess.check_output(
        ["nm", "-u", objects[0]], text=True))
    subprocess.run([cxx, *objects, "-Wl,--gc-sections",
                    *["-Wl,--wrap=" + name for name in sorted(set(observers))],
                    "-pthread", sdk / "lib/libat1_vulkan.so", "-Wl,-rpath," + str(sdk / "lib"),
                    "-o", work / "visual-block"], check=True)


def check_sdk(root, sdk):
    relative = runtime_tree(root).relative_to(root) / "engine/vulkan"
    receipt = json.loads((sdk / "build-receipt.json").read_text())
    files = {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
             for p in (root / relative).rglob("*") if p.is_file() and "target" not in p.relative_to(root).parts}
    if receipt["sources"] != files:
        raise ValueError(f"Vulkan SDK does not match {root}")
    return fixture_library_digest(sdk, "libat1_vulkan.so", receipt)


def plane_hashes(file, args, first_frame):
    planes = []
    sizes = [args.width * args.height * 4] * 3
    if args.drawable:
        sizes.append(args.drawable[0] * args.drawable[1] * 4)
    count = 16 if args.changing_roster else 8 if args.alternate_backdrop or args.moving_field else 4
    with file.open("rb") as stream:
        for frame in range(first_frame, first_frame + count):
            phase = []
            for channel, size in enumerate(sizes):
                data = stream.read(size)
                if len(data) != size:
                    raise ValueError("incomplete color/depth readback")
                if channel == 3 and data[3::4].count(255) != size // 4:
                    raise ValueError(f"incorrect drawable alpha on capture frame {frame}")
                if args.alternate_backdrop and channel == 0:
                    expected_corner = (83, 39, 121, 128) if (frame // 4) % 2 else (0, 0, 0, 128)
                    if tuple(data[:4]) != expected_corner:
                        raise ValueError(f"incorrect backdrop on capture frame {frame}")
                phase.append(hashlib.sha256(data).hexdigest())
            planes.append(phase)
        if stream.read(1):
            raise ValueError("extra data after last phase")
    for start in range(0, len(planes), 4):
        if any(len(set(channel)) != 4 for channel in zip(*planes[start:start + 4])):
            raise ValueError("four moving phases must produce distinct color, raw Z and float Z")
    if (args.moving_field or args.changing_roster) and any(planes[i][0] == planes[i + 4][0] for i in range(4)):
        raise ValueError("each publication must change visible pixels at the same sampled pose")
    if args.changing_roster:
        for i in range(8):
            # At AREF=255 the translucent terrain loses its depth write.
            # Changing the clear, vertices or scissor changes the RGB image.
            channel = 1 if i % 4 == 1 else 0
            if planes[i][channel] == planes[i + 8][channel]:
                raise ValueError(f"terrain mutation {i} produced the unchanged prefix")
    return planes


def measure(args, order, *, queue_trace=False, incremental=False):
    pairs = 1 if queue_trace else args.pairs
    prefix = ("incremental-" if incremental else "") + ("queue-" if queue_trace else "")
    rows = {name: [] for name in order}
    publication_frames = {name: [] for name in order}
    source_preparation = {name: [] for name in order}
    stages = {name: [] for name in order}
    work_counts = {name: dict(depth_exports=0, field_folds=0, color_copies=0) for name in order}
    look = getattr(args, "look", 0)
    options = []
    if incremental:
        options.append("--incremental")
    if args.captured_field:
        options.append("--captured-field")
    if args.wide_camera:
        options.append("--wide-camera")
    if args.battle_actors:
        options.append("--battle-actors")
    if args.changing_roster:
        options.append("--changing-roster")
    if args.moving_field:
        options.append("--moving-field")
    if args.alternate_backdrop:
        options.append("--alternate-backdrop")
    if args.drawable:
        options.extend(["--drawable", *map(str, args.drawable)])
        if look:
            options.extend(["--look", str(look)])
    expected = None
    adapters = set()
    for pair in range(pairs):
        for name in (order if pair % 2 == 0 else order[::-1]):
            work = args.work / name
            planes = work / "capture.bin"
            env = os.environ | {"LP_NUM_THREADS": str(args.threads), "PS2_TILE_THREAD": "0",
                                "XDG_RUNTIME_DIR": str(work), "XDG_CACHE_HOME": str(work / "cache")}
            # Timestamp instrumentation adds command buffers. Never mix
            # its samples with the uninstrumented acceptance measurement.
            env.pop("AT1_VK_QUEUE_TIMING", None)
            if queue_trace:
                env["AT1_VK_QUEUE_TIMING"] = "1"
            sdk = getattr(args, name + "_sdk", None)
            if sdk:
                lib = str(sdk / "lib")
                env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, (lib, env.get("LD_LIBRARY_PATH"))))
            if not args.hardware:
                env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"
            else:
                env.pop("AT1_TEST_SOFTWARE_ADAPTER", None)
            result = subprocess.run([work / "visual-block", str(args.width), str(args.height),
                                     str(args.warmup), str(args.samples), planes, *options],
                                    env=env, text=True, capture_output=True)
            log = result.stdout + result.stderr
            (work / f"{prefix}pair-{pair + 1}.log").write_text(log)
            if result.returncode or "Validation Error" in log or "[at1-vulkan-validation] ERROR:" in log:
                raise RuntimeError(f"benchmark exit {result.returncode}\n{log[-4000:]}")
            adapter = re.search(r"^\[gpu\] Vulkan: (.+)$", log, re.M)
            if not adapter:
                raise ValueError("missing Vulkan adapter identity")
            if args.hardware and "(software device)" in adapter[1]:
                raise ValueError(f"hardware comparison selected a software device: {adapter[1]}")
            adapters.add(adapter[1])
            if len(adapters) != 1:
                raise ValueError("all runs must use the same Vulkan adapter")
            measured = re.findall(
                r"^SAMPLE (\d+) ([\d.]+) exports=(\d+) folds=(\d+) color_copies=(\d+)"
                r" gathers=(\d+) raster_folds=(\d+) ordered_passes=(\d+)$",
                result.stdout, re.M)
            if len(measured) != args.samples or [int(r[0]) for r in measured] != [
                    (i + args.warmup) % 4 for i in range(args.samples)]:
                raise ValueError("missing samples or incorrect time sequence")
            for column, key in enumerate(work_counts[name], 2):
                work_counts[name][key] += sum(int(row[column]) for row in measured)
            hashes = plane_hashes(planes, args, args.warmup + args.samples)
            if expected is None:
                expected = hashes
            if hashes != expected:
                raise ValueError(f"{name} pair {pair + 1}: output differs from baseline")
            planes.unlink()
            work_samples = re.findall(r"^WORK (\d+) copied_texels=(\d+) compute_groups=(\d+)$", result.stdout, re.M)
            if [row[0] for row in work_samples] != [row[0] for row in measured]:
                raise ValueError("missing or reordered work counters")
            timed = re.findall(r"^STAGES (\d+) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$",
                               result.stdout, re.M)
            if [r[0] for r in timed] != [r[0] for r in measured]:
                raise ValueError("missing or reordered frame-stage measurements")
            receipts = re.findall(r"^RECEIPT (\d+) (\d+)$", result.stdout, re.M)
            if [r[0] for r in receipts] != [r[0] for r in measured]:
                raise ValueError("missing or reordered submission receipts")
            ids = [int(receipt) for _, receipt in receipts]
            if any(index <= 0 for index in ids) or ids != sorted(set(ids)):
                raise ValueError("submission receipts must be unique and strictly increasing")
            gpu_times = {}
            if queue_trace:
                for receipt, ns in re.findall(r"^\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)$", result.stderr, re.M):
                    receipt = int(receipt)
                    if receipt in gpu_times:
                        raise ValueError("duplicate native queue timestamp")
                    gpu_times[receipt] = int(ns) / 1e6
                if any(receipt not in gpu_times for receipt in ids):
                    raise ValueError("missing native GPU timestamps for measured frames")
            run_rows = []
            for index, (phase, publication, recording, submit, retirement, cpu, process_cpu) in enumerate(timed):
                values = list(map(float, (publication, recording, submit, retirement, cpu, process_cpu)))
                row = dict(zip(("publication_ms", "recording_ms", "submit_ms", "retirement_ms",
                                "recording_thread_cpu_ms", "process_cpu_ms"), values))
                row.update(pair=pair + 1, frame=args.warmup + index, phase=int(phase), receipt=ids[index],
                           total_ms=sum(values[:4]), measured_ms=float(measured[index][1]))
                row.update(copied_texels=int(work_samples[index][1]), compute_groups=int(work_samples[index][2]))
                sample = measured[index]
                row.update(depth_exports=int(sample[2]), field_batches=int(sample[3]), color_copies=int(sample[4]))
                parts = tuple(map(int, sample[5:]))
                row.update(zip(("field_gathers", "field_raster_folds", "field_ordered_passes"), parts))
                if sum(parts[1:]) != row["field_batches"]:
                    raise ValueError("Field stage counters disagree with resolved batches")
                if queue_trace:
                    row["gpu_ms"] = gpu_times[ids[index]]
                if abs(sum(values[1:4]) - row["measured_ms"]) > 0.00001:
                    raise ValueError("stage timings do not cover the complete measured frame")
                run_rows.append(row)
            stages[name].extend(run_rows)
            if args.moving_field or args.changing_roster:
                # FULL includes rebuilding the displaced terrain on each publication.
                full = re.findall(r"^FULL (\d+) ([\d.]+)$", result.stdout, re.M)
                if [phase for phase, _ in full] != [row[0] for row in measured]:
                    raise ValueError("missing publication-to-completion measurements")
                publication_frames[name].extend(float(ms) for phase, ms in full if args.changing_roster or phase == "0")
                for (phase, total), sample in zip(full, measured):
                    if args.changing_roster or phase == "0":
                        source_preparation[name].append(float(total) - float(sample[1]))
                for (_, ms), row in zip(full, run_rows):
                    if abs(float(ms) - row["total_ms"]) > 0.00001:
                        raise ValueError("stage timings do not cover the full publication-to-retirement frame")
                rows[name].extend(float(ms) for _, ms in full)
            else:
                rows[name].extend(float(row[1]) for row in measured)
    def stats(times):
        quantiles = statistics.quantiles(times, n=1000, method="inclusive") if len(times) > 1 else times * 999
        return {"samples": len(times), "total_ms": sum(times), "p50_ms": statistics.median(times),
                "p95_ms": quantiles[949], "p99_ms": quantiles[989], "p999_ms": quantiles[998]}
    summary = {name: stats(times) for name, times in rows.items()}
    summary["evidence"] = "hardware_fixture" if args.hardware else "correctness_only"
    summary["work_counts"] = work_counts
    if args.hardware:
        summary["speedup"] = sum(rows["baseline"]) / sum(rows["candidate"])
        summary["p99_ratio"] = summary["candidate"]["p99_ms"] / summary["baseline"]["p99_ms"]
        summary["minimum_speedup"] = args.min_speedup
        summary["maximum_p99_ratio"] = args.max_p99_ratio
    # Preserve the exact slow samples, not a sum of unrelated marginal p99s.
    # In a roster/moving Field run use the full publication interval.
    rank_key = "total_ms" if args.moving_field or args.changing_roster else "measured_ms"
    stage_keys = ("publication_ms", "recording_ms", "submit_ms", "retirement_ms",
                  "recording_thread_cpu_ms", "process_cpu_ms")
    if queue_trace:
        stage_keys += ("gpu_ms",)
    summary["stages"] = {name: {key: stats([row[key] for row in samples])
                               for key in stage_keys} for name, samples in stages.items()}
    summary["runs"] = {name: [dict(pair=pair, **stats([
        row[rank_key] for row in samples if row["pair"] == pair]))
        for pair in range(1, pairs + 1)] for name, samples in stages.items()}
    summary["slowest_one_percent"] = {
        name: sorted(samples, key=lambda row: row[rank_key], reverse=True)[:max(1, math.ceil(len(samples) / 100))]
        for name, samples in stages.items()}
    if args.moving_field or args.changing_roster:
        summary["publication_frames"] = {side: stats(times) for side, times in publication_frames.items()}
        summary["preparation_before_render_ms"] = {side: stats(times) for side, times in source_preparation.items()}
    summary["work_totals"] = {
        name: {key: sum(frame[key] for frame in samples) for key in ("copied_texels", "compute_groups")}
        for name, samples in stages.items()
    }
    summary["captured_field"] = args.captured_field
    summary["wide_camera"] = args.wide_camera
    summary["battle_actors"] = args.battle_actors
    summary["drawable"] = args.drawable
    summary["look"] = look
    summary["moving_field"] = args.moving_field
    summary["changing_roster"] = args.changing_roster
    summary["adapter"] = next(iter(adapters))
    summary["alternate_backdrop"] = args.alternate_backdrop
    summary["extent"] = [args.width, args.height]
    summary["pairs"] = pairs
    summary["queue_timestamps"] = queue_trace
    summary["incremental"] = incremental
    summary["warmup_per_run"] = args.warmup
    summary["phase_plane_sha256"] = expected
    summary["samples_per_revision"] = len(rows["baseline"])
    if hasattr(args, "sdk_hashes"):
        summary["vulkan_library_sha256"] = args.sdk_hashes
    (args.work / f"{prefix}result.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary, indent=2))
    return summary


def main():
    if len(sys.argv) == 6 and sys.argv[1] == "--build":
        root, sdk, work = map(Path, sys.argv[2:5])
        build(root, sdk, work, sys.argv[5])
        return
    parser = argparse.ArgumentParser(description=__doc__)
    for side in ("baseline", "candidate"):
        parser.add_argument("--" + side, type=Path, required=True)
        parser.add_argument(f"--{side}-sdk", type=Path, help=f"SDK built from the {side} revision")
    parser.add_argument("--sdk", type=Path, help="shared SDK if Vulkan sources match on both revisions")
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--pairs", type=int, default=2)
    parser.add_argument("--samples", type=int, default=16)
    parser.add_argument("--warmup", type=int, default=8)
    parser.add_argument("--width", type=int, default=2560)
    parser.add_argument("--height", type=int, default=1440)
    parser.add_argument("--threads", type=int, default=4)
    parser.add_argument("--look", type=int, choices=range(8), default=0,
                        help="presentation look bits: edge AA (1), soft (2) and sharp (4)")
    parser.add_argument("--drawable", type=int, nargs=2, metavar=("WIDTH", "HEIGHT"),
                        help="include the production display pass to a BGRA drawable on the same GPU submission; "
                             "e.g. --width 3200 --height 1800 --drawable 2560 1440 for 125%% QHD")
    parser.add_argument("--min-speedup", type=float,
                        help="optional minimum baseline / candidate time ratio; requires --hardware")
    parser.add_argument("--max-p99-ratio", type=float,
                        help="optional maximum candidate / baseline p99 ratio; requires --hardware")
    terrain = parser.add_mutually_exclusive_group()
    terrain.add_argument("--changing-roster", action="store_true",
                         help="replace the downstream actor roster on every sample and time its publication")
    terrain.add_argument("--moving-field", action="store_true",
                         help="rebuild the displaced indexed terrain on every fourth sample and include its source work")
    terrain.add_argument("--alternate-backdrop", action="store_true",
                        help="change the authored clear at every fourth visual sample and check both backdrops")
    parser.add_argument("--wide-camera", action="store_true",
                        help="use the widescreen scene projection, independently of drawable dimensions")
    parser.add_argument("--battle-actors", action="store_true",
                        help="include small and tessellated moving rigid HiP models and a rotated battle particle")
    parser.add_argument("--captured-field", action="store_true",
                        help="retain the actual rasterized Field attachments as the background of the moving World")
    parser.add_argument("--hardware", action="store_true",
                        help="report performance on a real Vulkan GPU; otherwise check correctness only")
    parser.add_argument("--trace-queue", action="store_true",
                        help="run a separate timestamped A/B pair for each compared recording mode")
    parser.add_argument("--compare-incremental", action="store_true",
                        help="also compare production completed-output repair, retaining the original full-record gate")
    args = parser.parse_args()
    if min(args.pairs, args.threads, args.width, args.height) < 1 or args.samples < 4 or args.warmup < 0:
        parser.error("use positive dimensions, threads and pairs, at least four samples and nonnegative warmup")
    if args.captured_field and (args.alternate_backdrop or args.changing_roster):
        parser.error("--captured-field supports an unchanged background or --moving-field")
    if args.drawable and min(args.drawable) < 1:
        parser.error("drawable dimensions must be positive")
    if args.look and not args.drawable:
        parser.error("--look requires --drawable")
    if not args.hardware and (args.min_speedup is not None or args.max_p99_ratio is not None):
        parser.error("performance thresholds require --hardware; software Vulkan is correctness-only")
    if args.min_speedup is not None and (not math.isfinite(args.min_speedup) or args.min_speedup <= 0):
        parser.error("minimum speedup must be positive and finite")
    if args.max_p99_ratio is not None and (not math.isfinite(args.max_p99_ratio) or args.max_p99_ratio <= 0):
        parser.error("maximum p99 ratio must be positive and finite")
    args.work = args.work.resolve()
    args.sdk_hashes = {}
    for name in ("baseline", "candidate"):
        root = getattr(args, name).resolve()
        sdk = getattr(args, name + "_sdk") or args.sdk
        if not sdk:
            parser.error(f"supply --{name}-sdk or --sdk")
        sdk = sdk.resolve()
        work = args.work / name
        work.mkdir(parents=True, exist_ok=True)
        setattr(args, name + "_sdk", sdk)
        args.sdk_hashes[name] = check_sdk(root, sdk)
        subprocess.run([sys.executable, __file__, "--build", root, sdk, work, args.compiler], check=True)
    order = ("baseline", "candidate")
    summary = measure(args, order)
    comparisons = [("full", summary)]
    if args.compare_incremental:
        repair = measure(args, order, incremental=True)
        if repair["phase_plane_sha256"] != summary["phase_plane_sha256"]:
            raise ValueError("completed-output repair differs from the full-record pixel oracle")
        comparisons.append(("incremental", repair))
    # Neither route can replace the original workload. Acceptance uses
    # only the uninstrumented samples, evaluated separately for each.
    failures = []
    for name, result in comparisons:
        if args.trace_queue:
            trace = measure(args, order, queue_trace=True, incremental=result["incremental"])
            if trace["phase_plane_sha256"] != result["phase_plane_sha256"]:
                raise ValueError(f"{name}: timestamp instrumentation changed the pixel oracle")
        if args.min_speedup is not None and result["speedup"] < args.min_speedup:
            failures.append(f"{name}: measured {result['speedup']:.2f}x; required {args.min_speedup:g}x")
        if args.max_p99_ratio is not None and result["p99_ratio"] > args.max_p99_ratio:
            failures.append(f"{name}: measured p99 ratio {result['p99_ratio']:.3f}; maximum {args.max_p99_ratio:g}")
    if failures:
        raise SystemExit("\n".join(failures))


if __name__ == "__main__":
    main()
