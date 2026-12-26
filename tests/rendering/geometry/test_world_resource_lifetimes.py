from native_fixture_build import NativeProgram, SANITIZERS

test_source_views_preserve_allocation_lifetimes = NativeProgram(
    ('tests/rendering/geometry/world_resource_lifetimes_cpu.cpp',),
    includes=('native', 'upstream/runtime/runtime/include'),
    flags=('-O2', *SANITIZERS),
    compiler='g++',
    timeout=90,
).test()
