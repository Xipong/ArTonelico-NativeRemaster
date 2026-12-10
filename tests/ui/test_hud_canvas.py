"""Pure original-HUD geometry, material conversion and atomic renderer admission."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_hud_canvas_cpu = NativeProgram(
    ('tests/ui/hud_canvas_cpu.cpp',),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
    flags=('-O1', '-g', *WARNINGS, *SANITIZERS),
    compiler='g++',
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1'),))


test_hud_unchanged_source_integration = NativeProgram(
    ('tests/ui/hud_canvas_cpu.cpp',),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
    flags=('-O1', '-g', *WARNINGS, *SANITIZERS),
    compiler='g++',
).test(args=('source-integration',), environment=(('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1'),))
