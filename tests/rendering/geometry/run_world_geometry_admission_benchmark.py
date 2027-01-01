"""Measure CPU-only World geometry admission against a selected packing-header revision.

No Vulkan/device/allocator timings or game FPS are inferred. Both implementations
use the current immutable source types, identical rows, and one CPU thread.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import statistics
import subprocess

ROOT = Path(__file__).resolve().parents[3]
CORE = "upstream/runtime/core"
PACKING = "runtime/src/render/gpu/world_mesh_packing.hpp"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-ref", required=True, help="Git revision providing the baseline packing header")
    parser.add_argument("--out", required=True, type=Path, help="JSON report; temporary sources live beside it")
    args = parser.parse_args()
    output = args.out.resolve()
    work = output.parent / (output.stem + "-work")
    work.mkdir(parents=True, exist_ok=True)
    legacy = f"upstream/runtime/{PACKING}"
    if subprocess.check_output(["git", "ls-tree", args.base_ref, "--", legacy], cwd=ROOT):
        baseline = subprocess.check_output(["git", "show", f"{args.base_ref}:{legacy}"], cwd=ROOT)
    else:
        pin = subprocess.check_output(["git", "rev-parse", f"{args.base_ref}:{CORE}"], cwd=ROOT, text=True).strip()
        baseline = subprocess.check_output(["git", "show", f"{pin}:{PACKING}"], cwd=ROOT / CORE)
    candidate = (ROOT / CORE / PACKING).read_bytes()
    (work / "baseline.hpp").write_bytes(baseline)
    (work / "candidate.hpp").write_bytes(candidate)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    binary = work / "geometry-admission"
    flags = ["-std=c++20", "-O2", "-DNDEBUG", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror"]
    subprocess.run([*compiler, *flags, "-I" + str(work),
                    "-I" + str(ROOT / "upstream/runtime/runtime/include"), "-I" + str(ROOT / "upstream/runtime/core/runtime/include"), "-I" + str(ROOT / "native"),
                    str(Path(__file__).with_name("benchmark_world_geometry_admission.cpp")),
                    "-o", str(binary)], check=True)
    cpu = None
    if hasattr(os, "sched_getaffinity"):
        cpu = min(os.sched_getaffinity(0))
        os.sched_setaffinity(0, {cpu})
    verification = json.loads(subprocess.check_output([str(binary), "verify"], text=True))
    results = []
    for vertices in (4, 96, 768):
        for storage in ("owned", "view"):
            for consumer in ("hidden", "visible"):
                row = json.loads(subprocess.check_output(
                    [str(binary), str(vertices), storage, consumer], text=True))
                row["median_ns_per_mesh"] = {
                    name: statistics.median(row[name]) for name in ("baseline", "candidate")}
                row["paired_percent"] = 100 * (statistics.median(
                    c / b for b, c in zip(row["baseline"], row["candidate"], strict=True)) - 1)
                results.append(row)
                old, new = row["median_ns_per_mesh"].values()
                print(f"{vertices:3d} {storage:5s} {consumer:7s}: "
                      f"{old:.3f} -> {new:.3f} ns/mesh ({row['paired_percent']:+.2f}% paired)", flush=True)
    report = {
        "scope": "CPU classification + first-consumer packing; excludes Vulkan, publication-owner allocation, GPU time and FPS",
        "base_commit": subprocess.check_output(["git", "rev-parse", args.base_ref], cwd=ROOT, text=True).strip(),
        "baseline_header_sha256": hashlib.sha256(baseline).hexdigest(),
        "candidate_header_sha256": hashlib.sha256(candidate).hexdigest(),
        "compiler": subprocess.check_output([*compiler, "--version"], text=True).splitlines()[0],
        "flags": flags, "cpu": cpu, "clock": "CLOCK_THREAD_CPUTIME_ID",
        "method": "64 immutable meshes; 7 interleaved pairs; exact full traits/packed words checked outside timer",
        **verification, "results": results,
    }
    output.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
