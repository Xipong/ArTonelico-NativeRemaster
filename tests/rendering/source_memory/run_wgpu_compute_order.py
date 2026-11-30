"""A/B single and grouped ordered compute on Windows hardware, invoked from WSL."""
import argparse
import json
import os
from pathlib import Path
from shutil import copy2
from statistics import median, quantiles
from subprocess import check_output, run


def windows(path):
    return check_output(["wslpath", "-w", str(path.resolve())], text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk-root", type=Path, required=True)
    parser.add_argument("--dxc-dir", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=3)
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    work = Path(os.environ["AGENT_OBJ_DIR"])
    out = Path(os.environ["AGENT_OUT_DIR"])
    sdk = args.sdk_root / "ps2-native-deps/windows-x64/wgpu-native"
    cxx = args.sdk_root / "llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe"
    source = Path(__file__).with_name("wgpu_compute_order.cpp")
    libraries = {"stock": sdk / "lib/libwgpu_native.a", "candidate": args.candidate}
    for name in ("dxcompiler.dll", "dxil.dll"):
        copy2(args.dxc_dir / name, work / name)
    for mode, library in libraries.items():
        binary = work / f"{mode}.exe"
        run([cxx, "-O3", "-DNDEBUG", "-std=c++20", "-I", windows(sdk / "include"),
             "-static-libgcc", "-static-libstdc++", windows(source), windows(library),
             "-lws2_32", "-luserenv", "-lntdll", "-ldbghelp", "-lsynchronization",
             "-o", windows(binary)], check=True)
        binary.chmod(0o755)
    results = {}
    for backend in ("dx12", "vulkan"):
        results[backend] = {}
        for case in ("split", "grouped", "debug"):
            samples = {mode: [] for mode in libraries}
            for round_index in range(args.rounds):
                for mode in tuple(libraries)[::(-1 if round_index % 2 else 1)]:
                    label = f"{backend}-{case}-{mode}-{round_index + 1}"
                    argv = [work / f"{mode}.exe", backend]
                    if case != "split":
                        argv.append(case)
                    with (out / f"{label}.csv").open("w") as data, (out / f"{label}.log").open("w") as log:
                        run(argv, cwd=work, stdout=data, stderr=log, check=True)
                    rows = (out / f"{label}.csv").read_text().splitlines()
                    if len(rows) != 120:
                        raise RuntimeError(f"{label}: expected 120 checked readbacks")
                    samples[mode].extend(int(row.split(",")[1]) / 1e6 for row in rows[20:])
            stats = {mode: {"samples": len(values), "p50_ms": median(values),
                            "p95_ms": quantiles(values, n=100)[94]}
                     for mode, values in samples.items()}
            if case == "split":
                results[backend].update(stats)
            else:
                results[backend][case] = stats
    (out / "compute-order.json").write_text(json.dumps(results, indent=2) + "\n")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
