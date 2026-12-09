"""Bounded compile/boundary smoke for the three production IOP read consumers."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess

P = Path(__file__).resolve().parents[2]
R = P / 'upstream/runtime/runtime'


def test_production_iop_read_publication_boundaries(tmp_path):
    compiler = shlex.split(os.environ.get('CXX', 'g++'))
    assert compiler and shutil.which(compiler[0]), 'C++20 compiler unavailable'
    binary = tmp_path / 'iop-read-publication'
    command = [*compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
               '-I' + str(P / 'native'), '-I' + str(R / 'include'), '-I' + str(R / 'src'),
               str(P / 'tests/runtime/iop_read_publication_cpu.cpp'),
               *[str(R / 'src/iop' / name) for name in ('io.cpp', 'cdvd.cpp', 'cdvdfsv.cpp')],
               '-pthread', '-o', str(binary)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    for operation, route in [(operation,route) for operation in ('restore','remount')
                             for route in ('cdvd','iop','ee','stream')]:
        args = [str(binary),operation,route]
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, result.stdout + result.stderr
        report = json.loads(result.stdout)
        assert report['case'] == 'iop-read-publication' and report['consumers'] == 3
        assert report['checks'] > 100
        print(operation, route, result.stdout.strip())
