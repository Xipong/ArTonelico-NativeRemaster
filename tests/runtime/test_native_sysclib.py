"""Execute registered production sysclib handlers against independent byte oracles."""
import json
import os
from pathlib import Path
import shlex
import subprocess


def test_native_sysclib_handlers(tmp_path):
    root = Path(__file__).resolve().parents[2]
    runtime = root / 'upstream/runtime'
    output = tmp_path / 'native-sysclib'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
               '-I' + str(runtime / 'runtime/include'), '-I' + str(root / 'native'),
               '-I' + str(runtime / 'runtime/src'),
               str(root / 'tests/runtime/native_sysclib_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_SYSCLIB_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], capture_output=True, text=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 12000
    assert (result['allocations_per_native_call'] == result['hardware_reads_per_native_call']
            == result['hardware_writes_per_native_call'] == 0)
