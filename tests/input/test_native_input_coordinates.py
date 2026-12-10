"""Pure client-coordinate mapping parity; no game or render execution."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_original_fit_mapping_parity = NativeProgram(
    ('tests/input/native_input_coordinates.cpp',),
    includes=('upstream/runtime/host', 'upstream/runtime/runtime/include', 'native'),
    flags=('-O1', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=30,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), expect=('coordinate parity PASS 216562',), timeout=15)
