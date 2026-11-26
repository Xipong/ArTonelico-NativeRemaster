"""Mode 37's native source author against its authenticated retail chain."""
import os
from pathlib import Path
import subprocess

import pytest

from effect_offset_slices import prepare_offset_retail, replay_offset_gs

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT/'upstream/runtime/engine'


def test_offset_recipe_retail(tmp_path):
    elf = prepare_offset_retail(tmp_path)
    binary = tmp_path/'offset-recipe'
    subprocess.run([
        os.getenv('AT1_EFFECT_TRACE_CXX', os.getenv('CXX', 'clang++')), '-std=c++20', '-O1', '-UNDEBUG',
        '-ffp-contract=off', '-DAT1_OFFSET_RETIREMENT', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I', ENGINE/'include', '-I', ENGINE.parent/'runtime/include', '-I', ROOT/'tests', '-I', tmp_path,
        ROOT/'tests/effect_offset_recipe_cpu.cpp', ENGINE/'effect_projection.cpp',
        ENGINE/'effect_wave.cpp', ENGINE/'hse_geometry.cpp', '-o', binary,
    ], check=True, timeout=120)
    subprocess.run([binary, elf, tmp_path], check=True, timeout=60)
    replay_offset_gs(tmp_path)


def test_offset_recipe_retail_vulkan(tmp_path):
    sdk_root = os.getenv('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        pytest.skip('requires pinned Linux WGPU SDK and Vulkan adapter')
    elf = prepare_offset_retail(tmp_path)
    sdk = Path(sdk_root).resolve()
    library = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    binary = tmp_path/'offset-vulkan'
    subprocess.run([
        os.getenv('AT1_EFFECT_TRACE_CXX', os.getenv('CXX', 'clang++')), '-std=c++20', '-O1', '-UNDEBUG',
        '-ffp-contract=off', '-DAT1_OFFSET_VULKAN', '-DAT1_OFFSET_RETIREMENT',
        '-I', ENGINE/'include', '-I', ENGINE.parent/'runtime/include', '-I', ROOT/'tests', '-I', tmp_path,
        '-I', sdk/'include', ROOT/'tests/effect_offset_recipe_cpu.cpp', ROOT/'tests/effect_offset_wgpu.cpp',
        *(ENGINE/name for name in ('effect_projection.cpp','effect_wave.cpp','wgpu_effect.cpp',
                                  'wgpu_scene.cpp','hse_geometry.cpp')),
        f'-Wl,-rpath,{library.parent}', library, '-pthread', '-o', binary,
    ], check=True, timeout=180)
    runtime=tmp_path/'runtime';runtime.mkdir(mode=0o700)
    env={**os.environ,'XDG_RUNTIME_DIR':str(runtime),'XDG_CACHE_HOME':str(tmp_path/'cache')}
    subprocess.run([binary,elf,tmp_path],check=True,timeout=60,env=env)
    replay_offset_gs(tmp_path)
    subprocess.run([binary,elf,tmp_path,'render'],check=True,timeout=180,env=env)
