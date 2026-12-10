"""HUD ownership and input geometry travel with completed native source draws.

Actual retail producer arithmetic is covered by the UI/font AOT differential
fixtures. This test exercises the production ownership observers and native
scopes under controlled caller/list memory, without scratch packet witnesses."""
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, SANITIZERS


test_native_hud_source = NativeProgram(
    ('tests/ui/native_hud_source_cpu.cpp', 'native/at1_widescreen.cpp'),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
    flags=('-O1', '-g', *WARNINGS, '-Wno-misleading-indentation', *SECTIONS, '-pthread', *SANITIZERS),
    compiler='g++',
    link=('-Wl,--gc-sections',),
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0'),), timeout=90)
