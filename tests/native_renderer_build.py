"""Compile Linux Vulkan fixtures against the production scene and material implementations."""
from native_fixture_build import build_fixture
from native_display_build import display_sources
import os
from pathlib import Path
import shlex

TESTS = Path(__file__).resolve().parent
ENGINE_SOURCES = ('vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                  'vulkan_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp')


def link_fixture(binary, sources, library, flags, link_flags, *, jobs, compile_timeout, link_timeout):
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    common = ['-std=c++20', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread']

    return build_fixture(binary, sources, compiler, [*common, *flags],
                         ['-Wl,--gc-sections', *link_flags, '-pthread', library, '-Wl,-rpath,' + str(library.parent)],
                         jobs=jobs, compile_timeout=compile_timeout, link_timeout=link_timeout)


def build_painter(binary, fixture, library, headers, *, flags=(), wraps=(),
                  jobs=3, compile_timeout=180, link_timeout=120):
    from vulkan_test_support import G, R, ROOT, painter_sources

    engine = R.parent / 'engine'
    sources = [fixture, *painter_sources(binary.parent), *display_sources(fixture, G), G / 'authored_painter.cpp',
               *(engine / name for name in ENGINE_SOURCES)]
    includes = (binary.parent, G, R / 'src', R / 'include', ROOT / 'native', TESTS, engine / 'include', headers)
    return link_fixture(binary, sources, library, [*flags, *('-I' + str(p) for p in includes)],
                        ['-Wl,--wrap=' + name for name in wraps],
                        jobs=jobs, compile_timeout=compile_timeout, link_timeout=link_timeout)


def build_native_renderer(source_root, work, fixture, sdk, link_flags=(), *, with_queue=False):
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = runtime.parent / 'engine'
    sources = [TESTS / fixture, TESTS / 'native_vulkan_boundaries.cpp',
               *display_sources(TESTS / fixture, gpu),
               runtime / 'src/render/renderer.cpp', *sorted((runtime / 'src/render/source').glob('*.cpp')),
               runtime / 'src/graphics_sync.cpp',
               gpu / 'hwdraw.cpp', *sorted((gpu / 'scene').glob('*.cpp')), gpu / 'at1_hd_textures.cpp', gpu / 'authored_painter.cpp',
               *(engine / name for name in ENGINE_SOURCES), engine / 'visual_scene.cpp']
    flags = ['-DAT1_NATIVE_VULKAN_WITH_RENDERER', '-O0']
    if with_queue:
        sources.append(runtime / 'src/render/queue.cpp')
        flags.append('-DAT1_NATIVE_VULKAN_WITH_QUEUE')
    for directory in (runtime / 'src', runtime / 'include', engine / 'include', source_root / 'native', sdk / 'include'):
        flags.extend(['-I', directory])
    return link_fixture(work / Path(fixture).stem, sources, (sdk / 'lib/libat1_vulkan.so').resolve(strict=True),
                        flags, link_flags, jobs=4, compile_timeout=180, link_timeout=90)
