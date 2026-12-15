"""A live drawable change never hands the scene owner an over-budget raster."""
from native_fixture_build import NativeProgram, WARNINGS

test_resize_preserves_a_valid_scene_raster = NativeProgram(
    ('tests/rendering/presentation/scene_raster_cpu.cpp',),
    includes=('upstream/runtime/runtime/src/render/gpu/display',
              'upstream/runtime/runtime/include', 'native'),
    flags=WARNINGS,
).test(expect=('native scene resize budget PASS',))
