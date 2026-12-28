"""Compile Linux Vulkan fixtures against the production scene and material implementations."""
from native_fixture_build import NativeProgram, core_includes, runtime_core
from native_display_build import display_sources
from native_renderer_sources import engine_sources, painter_boundary, painter_support_sources, scene_sources
from pathlib import Path

TESTS = Path(__file__).resolve().parent


def link_fixture(binary, sources, library, flags, link_flags, *, jobs, compile_timeout, link_timeout):
    common = ('-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread')
    return NativeProgram(tuple(sources), flags=(*common, *flags), compiler='clang++',
                         link=('-Wl,--gc-sections', *link_flags, library, '-Wl,-rpath,' + str(library.parent)),
                         timeout=compile_timeout).build(binary, jobs=jobs, link_timeout=link_timeout)


def build_painter(binary, fixture, library, headers, *, flags=(), wraps=(),
                  jobs=3, compile_timeout=180, link_timeout=120):
    from vulkan_test_support import G, R, ROOT

    engine = R.parent / 'engine'
    boundary = painter_boundary(ROOT, binary.parent)
    sources = [fixture, *painter_support_sources(ROOT, fixture, boundary)]
    includes = (binary.parent, G, R / 'src', R / 'include', ROOT / 'native', TESTS, engine / 'include', headers)
    return link_fixture(binary, sources, library, [*flags, *('-I' + str(p) for p in includes)],
                        ['-Wl,--wrap=' + name for name in wraps],
                        jobs=jobs, compile_timeout=compile_timeout, link_timeout=link_timeout)


def build_native_renderer(source_root, work, fixture, sdk, link_flags=(), *, with_queue=False):
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = runtime.parent / 'engine'
    sources = [TESTS / fixture, TESTS / 'native_vulkan_boundaries.cpp',
               source_root / 'native/at1_texture_labels.cpp',
               source_root / 'native/at1_widescreen.cpp',
               *display_sources(TESTS / fixture, gpu),
               runtime / 'src/render/renderer.cpp', *sorted((runtime / 'src/render/source').glob('*.cpp')),
               runtime / 'src/graphics_sync.cpp',
               *scene_sources(source_root), gpu / 'at1_hd_textures.cpp', gpu / 'authored_painter.cpp',
               *engine_sources(source_root), runtime_core(source_root) / 'engine/visual_scene.cpp']
    flags = ['-DAT1_NATIVE_VULKAN_WITH_RENDERER', '-O0']
    if with_queue:
        sources.append(runtime / 'src/render/queue.cpp')
        flags.append('-DAT1_NATIVE_VULKAN_WITH_QUEUE')
    for directory in (runtime / 'src', runtime / 'include', engine / 'include', source_root / 'native', sdk / 'include',
                      *core_includes(source_root)):
        flags.extend(['-I', directory])
    return link_fixture(work / Path(fixture).stem, sources, (sdk / 'lib/libat1_vulkan.so').resolve(strict=True),
                        flags, link_flags, jobs=4, compile_timeout=180, link_timeout=90)
