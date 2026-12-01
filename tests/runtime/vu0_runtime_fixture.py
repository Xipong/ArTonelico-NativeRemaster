"""Compile the complete VIF and VU0 owners with observable I/O boundaries."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def run_case(tmp_path, case):
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    binary = tmp_path / 'vu0-runtime'
    subprocess.run([
        *compiler, '-std=c++20', '-O1', '-ffp-contract=off',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
        '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
        '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        str(Path(__file__).with_name('vu0_runtime_cpu.cpp')),
        str(RUNTIME / 'src/vu_micro.cpp'), str(RUNTIME / 'src/vif.cpp'),
        str(RUNTIME / 'src/graphics_sync.cpp'), '-o', str(binary),
    ], check=True, timeout=120)
    result = subprocess.run([str(binary), case], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert result.stdout.strip() == case + ' PASS'
