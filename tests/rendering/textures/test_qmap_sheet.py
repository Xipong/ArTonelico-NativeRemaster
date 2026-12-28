"""Exact CPU proof of mixed-size QMap apron admission and samples."""
from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS

test_mixed_qmap_sheet = NativeProgram(
    ('tests/rendering/textures/qmap_sheet_cpu.cpp',),
    includes=('upstream/runtime/runtime/src/render/gpu', 'upstream/runtime/runtime/include',
              'upstream/runtime/core/engine/vulkan/include', 'upstream/runtime/engine/include', 'native'),
    flags=('-O1', *WARNINGS, *SANITIZERS),
).test(expect=('PASS mixed QMap source dimensions',),
       environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
