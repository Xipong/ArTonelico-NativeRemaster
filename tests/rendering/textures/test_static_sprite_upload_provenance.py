"""Real upload/copy/state/producer ownership hooks, with the existing fake WebGPU boundary.

This proves host provenance and command ordering, not GPU shader pixels. The
separate title WGPU regression covers rendering. No game assets are needed.
"""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_real_static_sprite_upload_provenance(tmp_path):
    cpp, exe = tmp_path / 'sprite-upload-provenance.cpp', tmp_path / 'sprite-upload-provenance'
    cpp.write_text('#define main upload_fixture_main\n#include "gpu_upload_batch_cpu.cpp"\n'
                   '#undef main\n#include "static_sprite_upload_provenance_cpu.inc"\n')
    runtime = ROOT / 'upstream/runtime'
    subprocess.run([
        os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
        '-Wno-missing-field-initializers', '-pthread',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(runtime / 'runtime/src'), '-I' + str(runtime / 'runtime/include'),
        '-I' + str(runtime / 'engine/include'), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'tests'), '-I' + str(ROOT / 'third_party/webgpu-headers/include'), str(cpp),
        str(runtime / 'runtime/src/gs/gpu/at1_hd_textures.cpp'), '-o', str(exe),
    ], check=True, timeout=180)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_SUBMIT_THREAD='0', ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
    subprocess.run([str(exe)], check=True, timeout=45, env=env)
