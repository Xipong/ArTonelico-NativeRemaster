"""Native settings reject obsolete input and retain real menu transactions."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_retired_video_settings_and_real_menu_transaction = NativeProgram(
    ('tests/ui/native_settings_schema_cpu.cpp',),
    includes=('upstream/runtime/host', 'native'),
    flags=('-O1', *WARNINGS, *SANITIZERS),
    compiler='g++',
    compiler_env=None,
    timeout=60,
).test(args=lambda work: (work,), timeout=10)
