"""Guest MMIO and FIFO conversion, including starvation mid-macroblock."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / "upstream/runtime/runtime"


def test_csc_pixels_and_command_completion(tmp_path):
    executable = tmp_path / "ipu-output"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "c++")), "-std=c++20", "-O2",
        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
        "-I" + str(ROOT / "native"),
        "-I" + str(RUNTIME / "include"), "-I" + str(RUNTIME / "src"),
        Path(__file__).with_name("ipu_output.cpp"), RUNTIME / "src/memory.cpp",
        RUNTIME / "src/ipu/ipu.cpp", RUNTIME / "src/ipu/idct.cpp", "-o", executable,
    ], check=True)
    subprocess.run([executable], check=True)
