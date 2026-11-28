"""The standalone player's native scene interpolation clock and geometry."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream' / 'runtime' / 'engine'


def test_engine_scene_motion(tmp_path):
    out = tmp_path / 'motion'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I', ENGINE / 'include',
        ROOT / 'tests/rendering/presentation' / 'engine_scene_motion.cpp', ENGINE / 'scene_motion.cpp', '-o', out,
    ], check=True, timeout=45)
    subprocess.run([out], check=True, timeout=10)


def _run_scene_wgpu(tmp_path, assets=()):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        return pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned WGPU SDK for native Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libwgpu_native.so').resolve(strict=True)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    cache = tmp_path / 'cache'
    cache.mkdir()
    binary = tmp_path / 'motion-wgpu'
    runtime_source = ENGINE.parent / 'runtime'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include',
        '-I', runtime_source/'include', '-DAT1_MOTION_WITNESS_TEST',
        '-DAT1_MOTION_TEST_WRAP_NEW', '-Wl,--wrap=_Znwm',
        '-Wl,--wrap=wgpuBufferGetSize,--wrap=wgpuBufferGetUsage',
        ROOT / 'tests/rendering/presentation' / 'engine_scene_motion_wgpu.cpp', ENGINE / 'scene_motion.cpp',
        ENGINE / 'wgpu_scene.cpp', ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp', ENGINE / 'wgpu_scene_playback.cpp', ENGINE / 'motion_presenter.cpp', ENGINE / 'wgpu_effect.cpp', ENGINE / 'scene_renderer.cpp',
        ENGINE / 'effect_wave.cpp', ENGINE / 'hse_geometry.cpp', runtime_source/'src/os.cpp', library,
        f'-Wl,-rpath,{library.parent}', '-pthread', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary, *assets], check=True, timeout=60, cwd=tmp_path,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(cache),
                        **({'AT1_TEST_MOTION_WITNESS':'1'} if not assets else {})})


def test_engine_scene_motion_wgpu(tmp_path):
    _run_scene_wgpu(tmp_path)
    from test_probe_portable import module as probe
    from PIL import Image
    out=tmp_path/'private'; out.mkdir()
    proof=probe.retain_motion_witness(tmp_path,out,(1,2))
    assert (proof['slot'],proof['numerator'],proof['denominator'])==(1,4_166_667,16_666_667)
    for label,x in (('left',16),('middle',32),('right',80)):
        with Image.open(out/'motion-witness'/f'motion-{label}.ppm') as frame:
            assert frame.getpixel((x,30))==(255,0,0)
            assert frame.getpixel((x-1,30))==(0,0,255)
            assert frame.getpixel((52,30))==(0,255,0) # ordered occluder


@pytest.mark.skipif(os.environ.get('AT1_BENCH_QHD_MOTION') not in ('1', 'gpu'), reason='optional QHD/125% timing run')
def test_qhd_motion_benchmark(tmp_path):
    flag = '--bench-qhd-gpu' if os.environ['AT1_BENCH_QHD_MOTION'] == 'gpu' else '--bench-qhd'
    _run_scene_wgpu(tmp_path, (flag,))


def test_engine_scene_retail_hse_wgpu(tmp_path):
    from rendering.effects.test_effect_hse_source import extract_hse_effect_sources
    _run_scene_wgpu(tmp_path, extract_hse_effect_sources(tmp_path))


def test_engine_authored_model_motion_wgpu(tmp_path):
    installed = os.environ.get('AT1_MODEL_GAME_DATA')
    if not installed:
        return pytest.skip('set AT1_MODEL_GAME_DATA to installed retail components for authored motion')
    from test_native_model_tex2d_wgpu import retail_model
    resource = tmp_path / 'model.bin'
    resource.write_bytes(retail_model(Path(installed)))
    _run_scene_wgpu(tmp_path, (resource,))


def test_model_shadow_depth_wgpu(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        return pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned WGPU SDK for native Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libwgpu_native.so').resolve(strict=True)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    binary = tmp_path / 'model-shadow'
    rt = ENGINE.parent / 'runtime'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-ffunction-sections', '-fdata-sections', '-DPS2_GPU', '-DAT1_HSE_SHADOW', '-DAT1_NATIVE_MODEL_SHADOW',
        '-I', ENGINE / 'include', '-I', sdk / 'include', '-I', rt / 'include', '-I', rt / 'src',
        '-I', ROOT / 'native',
        ROOT / 'tests/rendering/presentation' / 'gpu_shadow_depth_wgpu.cpp',
        ENGINE / 'wgpu_scene.cpp', ENGINE / 'material_pipeline.cpp', ENGINE / 'texture_resource_manager.cpp', ENGINE / 'wgpu_effect.cpp', ENGINE / 'scene_renderer.cpp', ENGINE / 'effect_wave.cpp',
        ENGINE / 'hse_geometry.cpp', library, f'-Wl,-rpath,{library.parent}',
        '-Wl,--gc-sections,--wrap=wgpuDeviceCreateTexture', '-pthread', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=60,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')})
