#!/usr/bin/env python3
"""Check real flush/decode/raster submission offscreen on Linux Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-only', action='store_true', help='Run only the scalar fixture against a baseline tree.')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT',
                              '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/decode_batch_wgpu.cpp', *painter_sources(obj)[1:], G / 'authored_painter.cpp',
               *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (G, R / 'src', R / 'include', ROOT / 'native', engine / 'include', sdk / 'include')]]

    def compile_one(source):
        target = obj / (source.stem + '.o')
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'decode-batch'
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', '-pthread', str(lib), '-Wl,-rpath,' + str(lib.parent),
                    '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_SCALE='1', PS2_DECODE_CACHE='0')
    for variant in ('--scalar',) if args.reference_only else ('--scalar', 'default', '--limited'):
        child = {**env, 'PS2_DECODE_BATCH': '0'} if variant == '--scalar' else env
        subprocess.run([binary, variant], check=True, timeout=120, env=child)


if __name__ == '__main__':
    main()
