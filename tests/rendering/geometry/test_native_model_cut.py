"""Receipt-gated model raster proposal against retained installed HiP data."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import subprocess
import os

import pytest

from test_native_model_tex2d_wgpu import retail_model

ROOT=Path(__file__).resolve().parents[3]


def test_hip_opaque_raster_cut_proof(tmp_path):
    installed=os.environ.get('AT1_MODEL_GAME_DATA')
    if not installed:
        pytest.skip('requires installed HiP asset via AT1_MODEL_GAME_DATA')
        return
    original=retail_model(Path(installed))
    binary=tmp_path/'hip-cut'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I',ROOT/'upstream/runtime/engine/include',ROOT/'tests/rendering/geometry/native_model_cut_cpu.cpp',
                    '-o',binary],check=True,timeout=60)
    result=subprocess.run([binary],input=original,capture_output=True,timeout=10,
                          env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
    if result.returncode:
        pytest.fail(result.stderr.decode(errors='replace'))
    print(result.stdout.decode().strip())
    assert b'16 legacy fallbacks' in result.stdout
