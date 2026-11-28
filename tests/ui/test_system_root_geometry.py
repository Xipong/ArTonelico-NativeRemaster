"""Source packet admission and exact native pointer edges, without private data."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_source_meter_geometry_maps_at_native_publication(tmp_path):
    executable = tmp_path / 'system-root-geometry'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-error=deprecated-declarations',
               '-ffunction-sections', '-fdata-sections',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/host'),
               '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               str(ROOT/'tests/ui/system_root_geometry_cpu.cpp'), '-Wl,--gc-sections',
               '-o', str(executable)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(executable)], capture_output=True, text=True, timeout=30,
                            env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'PASS source meter admission and exact native fixed64 pointer geometry' in result.stdout
