"""Compile Linux Vulkan fixtures against the production scene and material implementations."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import subprocess

TESTS = Path(__file__).resolve().parent
ENGINE_SOURCES = ('vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                  'vulkan_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp')


def link_fixture(binary, sources, library, flags, link_flags, *, jobs, compile_timeout, link_timeout):
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    common = ['-std=c++20', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread']

    def compile_one(source):
        target = binary.with_name(source.stem + '.o')
        subprocess.run([*compiler, *common, *flags, '-c', source, '-o', target],
                       check=True, timeout=compile_timeout)
        return target

    with ThreadPoolExecutor(jobs) as pool:
        objects = list(pool.map(compile_one, sources))
    subprocess.run([*compiler, *objects, '-Wl,--gc-sections', *link_flags, '-pthread',
                    library, '-Wl,-rpath,' + str(library.parent), '-o', binary],
                   check=True, timeout=link_timeout)
    return binary


def build_painter(binary, fixture, library, headers, *, flags=(), wraps=(), embedded_hwdraw=False,
                  jobs=3, compile_timeout=180, link_timeout=120):
    from vulkan_test_support import G, R, ROOT, painter_sources

    engine = R.parent / 'engine'
    sources = [fixture, *painter_sources(binary.parent), G / 'authored_painter.cpp',
               *(engine / name for name in ENGINE_SOURCES)]
    if embedded_hwdraw:
        sources.remove(G / 'hwdraw.cpp')
    includes = (binary.parent, G, R / 'src', R / 'include', ROOT / 'native', TESTS, engine / 'include', headers)
    return link_fixture(binary, sources, library, [*flags, *('-I' + str(p) for p in includes)],
                        ['-Wl,--wrap=' + name for name in wraps],
                        jobs=jobs, compile_timeout=compile_timeout, link_timeout=link_timeout)


def build_native_renderer(source_root, work, fixture, sdk, link_flags=(), *, with_queue=False):
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = runtime.parent / 'engine'
    sources = [TESTS / fixture, TESTS / 'native_vulkan_boundaries.cpp',
               runtime / 'src/render/renderer.cpp', runtime / 'src/graphics_sync.cpp',
               gpu / 'hwdraw.cpp', gpu / 'at1_hd_textures.cpp', gpu / 'authored_painter.cpp',
               *(engine / name for name in ENGINE_SOURCES), engine / 'visual_scene.cpp']
    flags = ['-DAT1_NATIVE_VULKAN_WITH_RENDERER', '-O0']
    if with_queue:
        sources.append(runtime / 'src/render/queue.cpp')
        flags.append('-DAT1_NATIVE_VULKAN_WITH_QUEUE')
    for directory in (runtime / 'src', runtime / 'include', engine / 'include', source_root / 'native', sdk / 'include'):
        flags.extend(['-I', directory])
    return link_fixture(work / Path(fixture).stem, sources, (sdk / 'lib/libat1_vulkan.so').resolve(strict=True),
                        flags, link_flags, jobs=4, compile_timeout=180, link_timeout=90)
