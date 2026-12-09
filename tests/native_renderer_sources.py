"""Production source inventory shared by native painter fixture builders."""
from native_display_build import display_sources

ENGINE_SOURCES = ('vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                  'vulkan_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp')


def scene_sources(source_root):
    gpu = source_root / 'upstream/runtime/runtime/src/render/gpu'
    return [gpu / 'hwdraw.cpp', *sorted((gpu / 'scene').glob('*.cpp'))]


def painter_boundary(fixture_root, directory):
    boundary = directory / 'boundaries.cpp'
    source = fixture_root / 'tests/native_vulkan_boundaries.cpp'
    boundary.write_text(source.read_text() +
                        'namespace ps2::renderer {std::uint32_t g_setup_generation=0;}\n')
    return boundary


def painter_support_sources(source_root, fixture, boundary):
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = runtime.parent / 'engine'
    return [boundary, *scene_sources(source_root),
            gpu / 'at1_hd_textures.cpp', *display_sources(fixture, gpu), gpu / 'authored_painter.cpp',
            *(engine / name for name in (*ENGINE_SOURCES, 'visual_scene.cpp'))]
