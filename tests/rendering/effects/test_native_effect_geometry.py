"""Presentation samples original effect geometry at one shared camera time."""
from native_fixture_build import NativeProgram, WARNINGS

test_native_effect_geometry = NativeProgram(
    ('tests/rendering/effects/native_effect_geometry_cpu.cpp',),
    includes=('upstream/runtime/runtime/include', 'native'),
    flags=('-O2', '-UNDEBUG', '-pthread', '-ffp-contract=off', *WARNINGS),
    compiler='clang++',
    sanitize_env='AT1_UI_SANITIZE',
).test(expect=('PASS native effects:',))
