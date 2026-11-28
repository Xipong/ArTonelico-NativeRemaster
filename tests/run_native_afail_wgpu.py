#!/usr/bin/env python3
"""Run via agent-storage with AT1_LINUX_WGPU_ROOT set to the Linux WGPU SDK."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ['AT1_LINUX_WGPU_ROOT'])
    library = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/native_afail_wgpu.cpp', *painter_sources(obj)[1:], G / 'authored_painter.cpp',
               *(engine / f'{name}.cpp' for name in ('wgpu_scene', 'material_pipeline', 'texture_resource_manager',
                                                    'wgpu_effect', 'scene_renderer', 'hse_geometry'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O0', '-UNDEBUG', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections',
             '-fdata-sections', '-pthread', *['-I' + str(p) for p in
             (obj, G, R / 'src', R / 'include', ROOT / 'native', engine / 'include', sdk / 'include')]]

    def compile_one(source):
        target = obj / f'{source.stem}.o'
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=150)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'native-afail'
    wraps = ('wgpuCommandEncoderBeginRenderPass', 'wgpuRenderPassEncoderDraw', 'wgpuQueueSubmit',
             'wgpuQueueSubmitForIndex', 'wgpuDeviceCreateTexture')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)

    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0',
               AT1_NATIVE_SNAPSHOT_COMPARE_QA='1')  # compare the two snapshot pipelines, not attachment depth
    reference, optimized = out / 'split.rgba-z32-f32', out / 'fused.rgba-z32-f32'
    for image, draws, settings in ((reference, '2', {'AT1_NATIVE_SPLIT_AFAIL_QA': '1'}), (optimized, '1', {})):
        result = subprocess.run([binary, image, draws], env=env | settings, capture_output=True, text=True, timeout=120)
        if result.returncode or 'Validation Error' in result.stderr:
            raise RuntimeError(f'{image.name} exit {result.returncode}\n{result.stdout}{result.stderr}')
        print(result.stdout, end='', flush=True)
    if reference.read_bytes() != optimized.read_bytes():
        raise RuntimeError('split and optimized RGBA8, R32Uint, or Depth32Float differ bitwise')
    print('PASS native integer AFAIL split → fused: 2 → 1 actual WGPU draws per shape, all three planes bitwise equal')


if __name__ == '__main__':
    main()
