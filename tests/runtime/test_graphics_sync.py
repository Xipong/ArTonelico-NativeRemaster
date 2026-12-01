"""Actual EE MMIO, DMA, VIF and graphics boundary without a renderer."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_ee_graphics_boundary(tmp_path):
    binary = tmp_path / 'graphics-sync'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               *('-I' + str(p) for p in (ROOT / 'native', RUNTIME / 'include', RUNTIME / 'src',
                                        RUNTIME.parent / 'engine/include')),
               str(Path(__file__).with_name('graphics_sync_cpu.cpp')),
               *(str(RUNTIME / 'src' / name) for name in
                 ('dmac.cpp', 'vif.cpp', 'hw.cpp', 'graphics_sync.cpp')),
               '-o', str(binary)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary], capture_output=True, text=True, timeout=30,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'owned source writes PASS' in run.stdout
