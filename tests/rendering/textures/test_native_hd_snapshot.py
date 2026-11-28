"""Owned original/DDS materials through the real Consumer and GS address tables."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_original_and_selected_texture_snapshots(tmp_path):
    runtime = Path(os.environ.get('AT1_RUNTIME_ROOT', ROOT / 'upstream/runtime'))
    gpu = runtime / 'runtime/src/gs/gpu'
    wgpu = Path(os.environ.get('AT1_WGPU_ROOT', ROOT / 'tests/vendor/wgpu-native'))
    binary = tmp_path / 'native-hd-snapshot'
    flags = ['-std=c++20', '-O1', '-g', '-DPS2_GPU', '-ffp-contract=off', '-pthread',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-missing-field-initializers']
    if os.environ.get('AT1_HD_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
    includes = ['-I' + str(p) for p in (tmp_path, gpu, runtime / 'runtime/src',
                runtime / 'runtime/include', runtime / 'engine/include', ROOT / 'native',
                ROOT / 'tests', wgpu / 'include')]
    result = subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *flags, *includes,
                             str(ROOT / 'tests/rendering/textures/native_hd_snapshot_cpu.cpp'),
                             str(gpu / 'at1_hd_textures.cpp'), '-o', str(binary)],
                            capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['PS2_GPU_SUBMIT_THREAD'] = '0'
    result = subprocess.run([str(binary), str(tmp_path / 'pack')], env=env,
                            capture_output=True, text=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_HD_SNAPSHOT PASS' in result.stdout
    print(result.stdout.strip())


def test_texture_snapshot_has_one_source_owner():
    for name in ('at1_hd_textures.hpp', 'at1_hd_textures.cpp'):
        assert not (ROOT / 'native' / name).exists()
        assert (ROOT / 'upstream/runtime/runtime/src/gs/gpu' / name).is_file()
