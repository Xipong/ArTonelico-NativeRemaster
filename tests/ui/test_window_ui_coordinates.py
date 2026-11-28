"""Actual window canvas transforms, independent of original GS geometry."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[2]


def test_window_ui_coordinates(tmp_path):
    exe=tmp_path/'window-coordinates'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20', '-O1',
                    '-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),
                    str(ROOT/'tests/ui/window_ui_coordinates_cpu.cpp'),'-o',str(exe)],
                   check=True,timeout=60)
    subprocess.run([str(exe)],check=True,timeout=30,
                   env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
