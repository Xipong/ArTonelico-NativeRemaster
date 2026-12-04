"""Exercise ordered input at the public game boundary and through a recorded stream."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / "upstream/runtime"


def test_timeline(tmp_path):
    binary = tmp_path / "timeline"
    subprocess.run([*shlex.split(os.environ.get("CXX", "c++")), "-std=c++20", "-O1",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    "-I" + str(ROOT / "native"), ROOT / "tests/input/native_input_events.cpp",
                    "-o", binary], check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})


def test_live_and_recorded_controller_ticks(tmp_path):
    binary = tmp_path / "game-input"
    command = [*shlex.split(os.environ.get("CXX", "c++")), "-std=c++20", "-O0",
               "-ffunction-sections", "-fdata-sections", "-pthread",
               "-include", str(ROOT / "tests/ee_pending_gcc.hpp")]
    for directory in ("runtime/include", "runtime/src", "engine/include", "host"):
        command.append("-I" + str(RUNTIME / directory))
    command += ["-I" + str(ROOT / "native"), ROOT / "tests/input/runtime_input_events.cpp",
                ROOT / "tests/ee_hotload_stubs.cpp", ROOT / "native/at1_native_controller.cpp",
                RUNTIME / "runtime/src/os.cpp", "-Wl,--gc-sections", "-o", binary]
    subprocess.run(command, check=True, timeout=240)
    replay = tmp_path / "inputs.txt"
    replay.write_text("ps2-inputs 1\nstart power-on frame 0\n"
                      "p1 1 2000 211 128 128 128 255 255 1\n"
                      "p2 1 4000 128 128 128 128 255 255 1\n"
                      "p2 3 4000 128 128 128 128 255 255 0\n"
                      "p1 4 0000 211 128 128 128 255 255 1\ne 4\n")
    subprocess.run([binary, replay], check=True, timeout=30)
