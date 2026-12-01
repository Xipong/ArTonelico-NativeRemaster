"""Compare exact World Field composition against ordered Vulkan raster on Windows.

Run through agent-storage from a WSL checkout, with AT1_SDK_ROOT set to the
shared toolchains directory. An alternate Vulkan SDK may be selected with
AT1_FIELD_VULKAN_SDK. This probe records no game data and opens no surface.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[2]
sys.path.insert(0, str(PROJECT / "tools"))
from windows_toolchain import DEFAULT_CXX, SDK_ROOT, windows_env, winpath


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--validation", action="store_true", help="check pixels under Vulkan validation and skip timing")
    args = parser.parse_args()
    output = Path(os.environ["AGENT_OUT_DIR"]).resolve()
    vulkan = Path(os.environ.get("AT1_FIELD_VULKAN_SDK") or SDK_ROOT / "vulkan-1.4.328.1/sdk")
    env = windows_env(output)
    options = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}

    def run(command: list[str], check: bool = True) -> int:
        return subprocess.run(command, cwd=output, env=env, timeout=120, check=check, **options).returncode

    compiler = vulkan / "Bin/glslc.exe"
    src = "world_field_ordering"
    shaders = (
        ("vert", "vertex", []),
        ("frag", "ordered", ["-DFIELD_ORDERED"]),
        ("frag", "gather", []),
        ("comp", "resolve", []),
    )
    binaries = []
    for extension, name, defines in shaders:
        binary = output / f"{name}.spv"
        run([str(compiler), "--target-env=vulkan1.2", "-O", *defines, "-I" + winpath(HERE),
             winpath(HERE / f"{src}.{extension}"), "-o", winpath(binary)])
        binaries.append(winpath(binary))
    probe = output / f"{src}.exe"
    run([str(DEFAULT_CXX), "-std=c++20", "-O2", "-static", "-Wall", "-Wextra", "-Werror",
         "-Wno-missing-field-initializers", "-I" + winpath(vulkan / "Include"), winpath(HERE / f"{src}.cpp"),
         winpath(vulkan / "Lib/vulkan-1.lib"), "-o", winpath(probe)])
    if os.name != "nt":
        probe.chmod(probe.stat().st_mode | 0o100)
    return run([str(probe), *binaries, *(["--validation"] if args.validation else [])], check=False)


if __name__ == "__main__":
    sys.exit(main())