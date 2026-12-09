"""Pure native action resolution parity; no game or render execution."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_original_action_projection_parity = NativeProgram(
    ('tests/input/native_action_state.cpp',),
    includes=('native', 'upstream/runtime/host', 'upstream/runtime/runtime/include'),
    flags=('-O1', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=30,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), expect=('action/projection parity 570912 cases',), timeout=15)
