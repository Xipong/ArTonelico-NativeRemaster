from native_fixture_build import NativeProgram


test_asset_alpha_support_preserves_ordered_pixels = NativeProgram(
    ('tests/rendering/geometry/qmap_alpha_support_cpu.cpp',),
    includes=('upstream/runtime/runtime/include', 'upstream/runtime/runtime/src/render/gpu', 'upstream/runtime/engine/include'),
    flags=('-O2', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'),
    compiler='clang++',
    timeout=90,
).test()
