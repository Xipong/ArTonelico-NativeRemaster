"""Device warmup and first typed recording against native Vulkan (no game assets)."""
import os
from pathlib import Path
import subprocess

import pytest  # pyright: ignore[reportMissingImports]

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / 'upstream' / 'runtime' / 'engine'


def test_effect_renderer_warmup(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        return pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned WGPU SDK for Vulkan readback')
    sdk = Path(sdk_root).resolve()
    library = (sdk / 'lib' / 'libwgpu_native.so').resolve(strict=True)
    binary = tmp_path / 'effect-renderer'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I', ENGINE / 'include', '-I', sdk / 'include', ROOT / 'tests' / 'effect_renderer_wgpu.cpp',
        *(ENGINE / name for name in ('wgpu_effect.cpp', 'wgpu_scene.cpp', 'hse_geometry.cpp')),
        *(f'-Wl,--wrap=wgpu{name}' for name in ('DeviceCreateRenderPipeline', 'DeviceCreateTexture', 'QueueWriteTexture',
                                               'CommandEncoderBeginRenderPass', 'DeviceCreateBuffer',
                                               'QueueWriteBuffer', 'RenderPassEncoderSetVertexBuffer')),
        f'-Wl,-rpath,{library.parent}', library, '-pthread', '-o', binary,
    ], check=True, timeout=90)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    env.pop('AT1_EFFECT_VERTEX_STREAM', None)
    subprocess.run([binary, '1'], check=True, timeout=60, env=env)  # normal PLAYER policy
    subprocess.run([binary, '0'], check=True, timeout=60, env={**env, 'AT1_EFFECT_VERTEX_STREAM': '0'})
