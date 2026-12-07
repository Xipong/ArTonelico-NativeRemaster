"""Compile a Linux Vulkan fixture with the production renderer and shader sources."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import subprocess


def build_native_renderer(source_root, work, fixture, sdk, link_flags=(), *, with_queue=False):
    tests = Path(__file__).resolve().parent
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = runtime.parent / 'engine'
    sources = [tests / fixture, tests / 'native_vulkan_boundaries.cpp',
               runtime / 'src/render/renderer.cpp', runtime / 'src/graphics_sync.cpp',
               *(gpu / (name + '.cpp') for name in ('hwdraw', 'at1_hd_textures', 'authored_painter')),
               *(engine / (name + '.cpp') for name in ('vulkan_scene', 'material_pipeline',
                 'texture_resource_manager', 'vulkan_effect', 'scene_renderer', 'hse_geometry', 'visual_scene'))]
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    flags = ['-std=c++20', '-DAT1_NATIVE_VULKAN_WITH_RENDERER', '-O0',
             '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread']
    if with_queue:
        sources.append(runtime / 'src/render/queue.cpp')
        flags.append('-DAT1_NATIVE_VULKAN_WITH_QUEUE')
    for directory in (runtime / 'src', runtime / 'include', engine / 'include', source_root / 'native', sdk / 'include'):
        flags.extend(['-I', directory])

    def compile_one(source):
        target = work / (source.stem + '.o')
        subprocess.run([*compiler, *flags, '-c', source, '-o', target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, sources))
    lib = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    binary = work / Path(fixture).stem
    subprocess.run([*compiler, *objects, *link_flags, '-Wl,--gc-sections', '-pthread', lib,
                    '-Wl,-rpath,' + str(lib.parent), '-o', binary], check=True, timeout=90)
    return binary
