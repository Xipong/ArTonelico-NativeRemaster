#!/usr/bin/env python3
"""Time and pixel-check the same moving Field + World workload in two worktrees."""
import argparse
import hashlib
import json
import os
import re
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
HARNESS = HERE / "visual_block_bench.cpp"


def build(root, sdk, work, cxx):
    # Each build imports and compiles the selected revision's shader embedder.
    # Keep its module state local to this process.
    sys.path.insert(0, str(root / "tests"))
    from vulkan_test_support import G, R, painter_sources

    engine = R.parent / "engine"
    sources = [HARNESS, G / "authored_painter.cpp"]
    sources.extend(p for p in painter_sources(work) if p.name != "hwdraw.cpp")
    sources.extend(engine / (n + ".cpp") for n in (
        "vulkan_scene", "material_pipeline", "texture_resource_manager", "vulkan_effect",
        "scene_renderer", "hse_geometry"))
    flags = ["-std=c++20", "-O1", "-g0", "-ffp-contract=off", "-ffunction-sections",
             "-fdata-sections", "-pthread", "-UNDEBUG"]
    if "g++" in Path(cxx).name:
        flags.extend(["--param=ggc-min-expand=10", "--param=ggc-min-heapsize=32768"])
    includes = [work, G, R / "src", R / "include", root / "native", root / "tests",
                engine / "include", sdk / "include"]
    flags.extend("-I" + str(path) for path in includes)
    objects = []
    for source in sources:
        obj = work / (source.stem + ".o")
        subprocess.run([cxx, *flags, "-c", source, "-o", obj], check=True)
        objects.append(obj)
    observers = re.findall(r"\b__real_(at1Vk\w+)", subprocess.check_output(
        ["nm", "-u", objects[0]], text=True))
    subprocess.run([cxx, *objects, "-Wl,--gc-sections",
                    *["-Wl,--wrap=" + name for name in sorted(set(observers))],
                    "-pthread", sdk / "lib/libat1_vulkan.so", "-Wl,-rpath," + str(sdk / "lib"),
                    "-o", work / "visual-block"], check=True)


def check_sdk(root, sdk):
    relative = Path("upstream/runtime/engine/vulkan")
    receipt = json.loads((sdk / "build-receipt.json").read_text())
    files = {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
             for p in (root / relative).rglob("*") if p.is_file() and "target" not in p.relative_to(root).parts}
    if receipt["sources"] != files:
        raise ValueError(f"Vulkan SDK does not match {root}")


def plane_hashes(file, width, height, alternate_backdrop, first_frame):
    planes = []
    size = width * height * 4
    with file.open("rb") as stream:
        for frame in range(first_frame, first_frame + (8 if alternate_backdrop else 4)):
            phase = []
            for channel in range(3):
                data = stream.read(size)
                if len(data) != size:
                    raise ValueError("incomplete color/depth readback")
                if alternate_backdrop and channel == 0:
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
    return planes


def measure(args, order):
    rows = {name: [] for name in order}
    expected = None
    adapters = set()
    for pair in range(args.pairs):
        for name in (order if pair % 2 == 0 else order[::-1]):
            work = args.work / name
            planes = work / "capture.bin"
            env = os.environ | {"LP_NUM_THREADS": str(args.threads), "PS2_TILE_THREAD": "0",
                                "XDG_RUNTIME_DIR": str(work), "XDG_CACHE_HOME": str(work / "cache")}
            if not args.hardware:
                env["AT1_TEST_SOFTWARE_ADAPTER"] = "1"
            else:
                env.pop("AT1_TEST_SOFTWARE_ADAPTER", None)
            result = subprocess.run([work / "visual-block", str(args.width), str(args.height),
                                     str(args.warmup), str(args.samples), planes,
                                     *(["--alternate-backdrop"] if args.alternate_backdrop else [])],
                                    env=env, text=True, capture_output=True)
            log = result.stdout + result.stderr
            (work / f"pair-{pair + 1}.log").write_text(log)
            if result.returncode or "Validation Error" in log or "[at1-vulkan-validation] ERROR:" in log:
                raise RuntimeError(log[-4000:])
            adapter = re.search(r"^\[gpu\] Vulkan: (.+)$", log, re.M)
            if not adapter:
                raise ValueError("missing Vulkan adapter identity")
            adapters.add(adapter[1])
            if len(adapters) != 1:
                raise ValueError("all runs must use the same Vulkan adapter")
            measured = re.findall(r"^SAMPLE (\d+) ([\d.]+) exports=(\d+) folds=(\d+) color_copies=(\d+)$",
                                  result.stdout, re.M)
            if len(measured) != args.samples or [int(r[0]) for r in measured] != [
                    (i + args.warmup) % 4 for i in range(args.samples)]:
                raise ValueError("missing samples or incorrect time sequence")
            if name == "baseline" and any(min(map(int, r[2:])) == 0 for r in measured):
                raise ValueError("baseline must execute depth export, Field resolve and framebuffer copies")
            hashes = plane_hashes(planes, args.width, args.height, args.alternate_backdrop,
                                  args.warmup + args.samples)
            if expected is None:
                expected = hashes
            if hashes != expected:
                raise ValueError(f"{name} pair {pair + 1}: output differs from baseline")
            planes.unlink()
            rows[name].extend(float(row[1]) for row in measured)
    def stats(times):
        return {"total_ms": sum(times), "p50_ms": statistics.median(times),
                "p95_ms": statistics.quantiles(times, n=100, method="inclusive")[94]}
    summary = {name: stats(times) for name, times in rows.items()}
    summary["speedup"] = sum(rows["baseline"]) / sum(rows["candidate"])
    summary["adapter"] = next(iter(adapters))
    summary["alternate_backdrop"] = args.alternate_backdrop
    summary["extent"] = [args.width, args.height]
    summary["pairs"] = args.pairs
    summary["warmup_per_run"] = args.warmup
    summary["phase_plane_sha256"] = expected
    summary["samples_per_revision"] = len(rows["baseline"])
    (args.work / "result.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary, indent=2))
    if summary["speedup"] < 6:
        raise SystemExit("Whole-block speedup is below 6x")


def main():
    if len(sys.argv) == 6 and sys.argv[1] == "--build":
        root, sdk, work = map(Path, sys.argv[2:5])
        build(root, sdk, work, sys.argv[5])
        return
    parser = argparse.ArgumentParser(description=__doc__)
    for side in ("baseline", "candidate"):
        parser.add_argument("--" + side, type=Path, required=True)
    parser.add_argument("--sdk", type=Path, required=True, help="revision-matched SDK from tools/build_vulkan.py")
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--pairs", type=int, default=2)
    parser.add_argument("--samples", type=int, default=16)
    parser.add_argument("--warmup", type=int, default=8)
    parser.add_argument("--width", type=int, default=2560)
    parser.add_argument("--height", type=int, default=1440)
    parser.add_argument("--threads", type=int, default=4)
    parser.add_argument("--alternate-backdrop", action="store_true",
                        help="change the authored clear at every fourth visual sample and check both backdrops")
    parser.add_argument("--hardware", action="store_true")
    args = parser.parse_args()
    if min(args.pairs, args.threads, args.width, args.height) < 1 or args.samples < 4 or args.warmup < 0:
        parser.error("use positive dimensions, threads and pairs, at least four samples and nonnegative warmup")
    args.work = args.work.resolve()
    for name in ("baseline", "candidate"):
        root, sdk = getattr(args, name).resolve(), args.sdk.resolve()
        work = args.work / name
        work.mkdir(parents=True, exist_ok=True)
        check_sdk(root, sdk)
        subprocess.run([sys.executable, __file__, "--build", root, sdk, work, args.compiler], check=True)
    measure(args, ("baseline", "candidate"))


if __name__ == "__main__":
    main()
