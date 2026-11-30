"""CPU contract of the exact source-memory coverage used by scene_writer.

Compile the real coverage and GS address code; record only the WebGPU buffer
write. Shader/pixel and transfer ordering evidence is separate.
"""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'


@pytest.fixture(scope='module')
def coverage_probe(tmp_path_factory):
    binary = tmp_path_factory.mktemp('ct24-coverage') / 'probe'
    fixture = ROOT / 'tests/rendering/source_memory/pc_scene_ct24_batch.inc'
    includes = (RUNTIME / 'src', RUNTIME / 'include', RUNTIME.parent / 'engine/include',
                ROOT / 'native', ROOT / 'third_party/webgpu-headers/include')
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               *('-I' + str(path) for path in includes), '-x', 'c++', str(fixture), '-o', str(binary)]
    subprocess.run(command, check=True, timeout=90)
    return binary


@pytest.mark.parametrize('case', ('tiled-banks', 'sparse-partial', 'complete-pages', 'compact-merges'))
def test_exact_ct24_coverage(coverage_probe, case):
    subprocess.run([coverage_probe, case], check=True, timeout=30)
