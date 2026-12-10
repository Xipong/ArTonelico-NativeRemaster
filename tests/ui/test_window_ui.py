"""Modern logical UI ownership, exact source frames and native present receipts."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_window_ui_cpu = NativeProgram(
    ('tests/ui/window_ui_cpu.cpp',),
    includes=('native',),
    flags=('-O1', '-g', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=90,
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1'),))
