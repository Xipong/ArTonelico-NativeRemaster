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


def test_sif_observes_only_its_ee_ranges(tmp_path):
    root = Path(__file__).resolve().parents[2]
    runtime = root / 'upstream/runtime/runtime'
    binary = tmp_path / 'sif-source-ranges'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-I' + str(runtime / 'src'), '-I' + str(runtime / 'include'),
        '-I' + str(runtime.parent / 'engine/include'), '-I' + str(root / 'native'),
        str(root / 'tests/runtime/iop_sif_observation.cpp'), '-o', str(binary),
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=10)
