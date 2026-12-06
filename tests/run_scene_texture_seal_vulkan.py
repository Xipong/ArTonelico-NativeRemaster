#!/usr/bin/env python3
"""Verify retained native source pixels, resize, cancellation and recovery on Vulkan."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from vulkan_test_support import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    obj.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/scene_texture_seal_vulkan.cpp', *painter_sources(obj), G / 'authored_painter.cpp',
               *(engine / name for name in ('vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'vulkan_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-UNDEBUG', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I'+str(p) for p in (obj, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    def compile_one(source):
        target = obj / (source.stem + '.o')
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=240)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'scene-texture-seal'
    wraps = ('at1VkEncoderBeginRenderPass', 'at1VkRenderPassDraw', 'at1VkRenderPassDrawWithState', 'at1VkSubmit',
             'at1VkEncoderCopyTextureToTexture', 'at1VkEncoderCopyTexturePair', 'at1VkEncoderCopyTextureTriple', 'at1VkEncoderCopyTextureToBuffer', 'at1VkDeviceCreateTexture',
             'at1VkTextureRelease')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap='+name for name in wraps],
                    '-pthread', str(library), '-Wl,-rpath,'+str(library.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'),
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0', PS2_DECODE_CACHE='0')
    result = subprocess.run([binary], env=env, capture_output=True, text=True, timeout=120)
    if result.returncode or 'Validation Error' in result.stderr:
        raise RuntimeError(f'Vulkan native source exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(result.stdout, end='', flush=True)


if __name__ == '__main__':
    main()
