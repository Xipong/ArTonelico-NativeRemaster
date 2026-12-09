"""Production pointer-space transport, independent of SDL and game data."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_pointer_spaces = NativeProgram(
    ('tests/input/pointer_spaces_cpu.cpp',),
    includes=('upstream/runtime/host', 'native', 'upstream/runtime/runtime/include'),
    flags=('-O1', '-g', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=60,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), expect=('pointer spaces PASS:',))
