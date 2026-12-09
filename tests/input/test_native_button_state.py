"""Native button lifecycle and dialogue click ownership without the game."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_original_button_lifecycle_parity = NativeProgram(
    ('tests/input/native_button_state.cpp',),
    includes=('upstream/runtime/host', 'upstream/runtime/runtime/include'),
    flags=('-O1', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=30,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), timeout=15)


test_dialogue_click_respects_owner_and_tick = NativeProgram(
    ('tests/input/native_button_state_sdl.cpp', 'upstream/runtime/host/keymap.cpp'),
    includes=('native', 'upstream/runtime/host', 'upstream/runtime/runtime/include'),
    flags=('-O1', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=60,
    sdl=True,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), timeout=15)
