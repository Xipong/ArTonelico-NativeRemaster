"""SDL input, resize notifications and drawable-only DPI changes."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_host_display_metrics = NativeProgram(
    ('tests/rendering/presentation/host_display_metrics.cpp', 'upstream/runtime/host/keymap.cpp'),
    includes=('upstream/runtime/host', 'native', 'upstream/runtime/runtime/include'),
    flags=('-O1', '-g', *WARNINGS, *SANITIZERS),
    compiler='g++',
    link=('-Wl,--wrap=SDL_GetWindowSizeInPixels',),
    sdl=True,
    timeout=90,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), expect=('host display metrics PASS:',))
