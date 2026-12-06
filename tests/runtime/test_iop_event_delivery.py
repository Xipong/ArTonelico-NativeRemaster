import os
from pathlib import Path
import shlex
import subprocess


def test_iop_masked_delivery(tmp_path):
    root = Path(__file__).resolve().parents[2]
    runtime = root / 'upstream/runtime/runtime'
    binary = tmp_path / 'iop-event-delivery'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-I' + str(runtime / 'src'), '-I' + str(runtime / 'include'),
        str(root / 'tests/runtime/iop_event_delivery.cpp'),
        str(runtime / 'src/iop/kernel.cpp'), '-o', str(binary),
    ], check=True)
    subprocess.run([binary], check=True, timeout=10)
