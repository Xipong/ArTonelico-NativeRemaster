"""Production source inventory shared by native painter fixture builders."""
from native_display_build import display_sources
from native_fixture_build import ROOT, runtime_core


def engine_sources(source_root=ROOT, *, core=None):
    scene = (core or runtime_core(source_root)) / 'engine'
    adapter = source_root / 'upstream/runtime/engine'
    return (scene / 'vulkan_scene.cpp', scene / 'material_pipeline.cpp', scene / 'texture_resource_manager.cpp',
            adapter / 'vulkan_effect.cpp', adapter / 'scene_renderer.cpp', adapter / 'hse_geometry.cpp')


def scene_sources(source_root):
    gpu = source_root / 'upstream/runtime/runtime/src/render/gpu'
    return [gpu / 'hwdraw.cpp', *sorted((gpu / 'scene').glob('*.cpp'))]


def painter_boundary(fixture_root, directory):
    boundary = directory / 'boundaries.cpp'
    source = fixture_root / 'tests/native_vulkan_boundaries.cpp'
    boundary.write_text(source.read_text() +
                        'namespace ps2::renderer {std::uint32_t g_setup_generation=0;}\n')
    return boundary


def painter_support_sources(source_root, fixture, boundary, *, core=None):
    core = core or runtime_core(source_root)
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    return [boundary, *scene_sources(source_root),
            gpu / 'at1_hd_textures.cpp', *display_sources(fixture, gpu), gpu / 'authored_painter.cpp',
            *engine_sources(source_root, core=core), core / 'engine/visual_scene.cpp']
