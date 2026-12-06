"""Exercise source, render receipt and presented-history consumers without retail data."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_scene_handoff_rejects_stale_frames(tmp_path):
    binary = tmp_path / "presentation-handoff"
    subprocess.run([*shlex.split(os.environ.get("CXX", "c++")), "-std=c++20",
                    "-Wall", "-Wextra", "-Werror", "-pthread",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    "-I" + str(ROOT / "native"),
                    str(Path(__file__).with_name("presentation_handoff.cpp")), "-o", str(binary)],
                   check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30)
