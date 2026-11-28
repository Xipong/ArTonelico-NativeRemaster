#!/usr/bin/env python3
"""Verify immutable native source lifetime and copy/allocation counts on WGPU."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    obj.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_WGPU_ROOT'])
    library = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/scene_texture_seal_wgpu.cpp', *painter_sources(obj)[1:], G / 'authored_painter.cpp',
               *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-UNDEBUG', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I'+str(p) for p in (obj, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    def compile_one(source):
        target = obj / (source.stem + '.o')
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=240)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'scene-texture-seal'
    wraps = ('wgpuCommandEncoderBeginRenderPass', 'wgpuRenderPassEncoderDraw', 'wgpuQueueSubmit', 'wgpuQueueSubmitForIndex',
             'wgpuCommandEncoderCopyTextureToTexture', 'wgpuCommandEncoderCopyTextureToBuffer', 'wgpuDeviceCreateTexture',
             'wgpuCommandEncoderBeginComputePass', 'wgpuTextureRelease')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap='+name for name in wraps],
                    '-pthread', str(library), '-Wl,-rpath,'+str(library.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    result = subprocess.run([binary], env=env, capture_output=True, text=True, timeout=120)
    expected = '[hw] optional scene allocation refused: Validation Error'
    if result.returncode or result.stderr.count(expected) != 1 or 'Validation Error' in result.stderr.replace(expected, ''):
        raise RuntimeError(f'WGPU native source exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(result.stdout, end='', flush=True)
    for eager in ('0', '1'):
        result = subprocess.run([binary, '--packed-export'], env=env | {'AT1_PACKED_EXPORT_EAGER_QA': eager},
                                capture_output=True, text=True, timeout=120)
        if result.returncode or 'Validation Error' in result.stderr:
            raise RuntimeError(f'packed export witness ({eager}) exit {result.returncode}\n{result.stdout}{result.stderr}')
        print(result.stdout, end='', flush=True)


if __name__ == '__main__':
    main()
