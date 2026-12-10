"""Semantic owners evaluate one game time independently of output cadence."""
from native_fixture_build import NativeProgram, WARNINGS


test_visual_owner_time_and_lifetime = NativeProgram(
    ('tests/rendering/presentation/visual_state.cpp',),
    includes=('upstream/runtime/runtime/include', 'upstream/runtime/host'),
    flags=('-O2', '-pthread', *WARNINGS, '-ffp-contract=off', '-fsanitize=undefined', '-fno-sanitize-recover=all'),
    timeout=60,
).test(timeout=10)
