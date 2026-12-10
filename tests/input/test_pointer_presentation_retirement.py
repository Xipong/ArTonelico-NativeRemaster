"""Only the currently displayed, complete UI geometry can authorize a click."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_pointer_presentation_retirement = NativeProgram(
    ('tests/input/pointer_presentation_retirement.cpp',),
    includes=('native', 'upstream/runtime/host', 'upstream/runtime/runtime/include'),
    flags=('-O1', *WARNINGS, '-pthread', *SANITIZERS), compiler='g++', timeout=90,
).test(environment={'ASAN_OPTIONS': 'detect_leaks=0'})
