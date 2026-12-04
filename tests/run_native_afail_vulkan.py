#!/usr/bin/env python3
"""Verify native alpha-failure color and depth against the independent pixel oracle."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from vulkan_test_support import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/native_afail_vulkan.cpp', *painter_sources(obj), G / 'authored_painter.cpp',
               *(engine / f'{name}.cpp' for name in ('vulkan_scene', 'material_pipeline', 'texture_resource_manager',
                                                    'vulkan_effect', 'scene_renderer', 'hse_geometry'))]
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
    wraps = ('at1HalEncoderBeginRenderPass', 'at1HalSubmit')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)

    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    image = out / 'native-afail.rgba-z32-f32'
    result = subprocess.run([binary, image], env=env, capture_output=True, text=True, timeout=120)
    if result.returncode or 'Validation Error' in result.stderr:
        raise RuntimeError(f'{image.name} exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(result.stdout, end='', flush=True)
    print('PASS native integer AFAIL: RGBA8, R32Uint, and Depth32Float match the independent oracle')


if __name__ == '__main__':
    main()
