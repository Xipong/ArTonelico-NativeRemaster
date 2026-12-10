"""Native draw admission and exact pointer edges, without private data."""
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, SANITIZERS


test_source_meter_geometry_maps_at_native_publication = NativeProgram(
    ('tests/ui/system_root_geometry_cpu.cpp',),
    includes=('native', 'upstream/runtime/host', 'upstream/runtime/runtime/include'),
    flags=('-O1', '-g', *WARNINGS, '-Wno-error=deprecated-declarations', *SECTIONS, *SANITIZERS),
    link=('-Wl,--gc-sections',), compiler='g++', timeout=90,
).test(environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'},
       expect=('PASS native page meter admission and exact fixed64 pointer geometry',))
