"""Exercise the ordinary title source and its real hwdraw fusion without PLAYER."""
import os
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import pytest  # pyright: ignore[reportMissingImports]

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def test_title_whole_fusion(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        return pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned WGPU SDK')
    sdk = Path(sdk_root)
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = R.parent / 'engine'
    sources = painter_sources(tmp_path)[1:]
    bounds = sources[0]
    original = bounds.read_text()
    frame = 'std::uint64_t frame_count(){return 0;}'
    assert original.count(frame) == 1
    bounds.write_text(original.replace(frame, 'std::uint64_t frame_count(){return 42;}'))
    sources += [ROOT / 'tests/title_whole_fusion_wgpu.cpp', G / 'authored_painter.cpp',
                *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                                             'wgpu_effect.cpp', 'scene_renderer.cpp', 'effect_wave.cpp', 'hse_geometry.cpp'))]
    compiler = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (tmp_path, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    def compile_one(source):
        obj = tmp_path / (source.stem + '.o')
        subprocess.run([compiler, *flags, '-c', str(source), '-o', str(obj)], check=True, timeout=120)
        return obj

    with ThreadPoolExecutor(max_workers=3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = tmp_path / 'title-whole'
    subprocess.run([compiler, *objects, '-Wl,--gc-sections,--wrap=wgpuCommandEncoderBeginRenderPass', '-pthread',
                    lib, '-Wl,-rpath,' + str(lib.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(tmp_path), XDG_CACHE_HOME=str(tmp_path/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0')
    result = subprocess.run([binary], env=env, capture_output=True, text=True, timeout=90)
    assert result.returncode == 0 and 'Validation Error' not in result.stderr, result.stdout + result.stderr
    print(result.stdout)
