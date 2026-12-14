"""Semantic owners evaluate one game time independently of output cadence."""
import sys

from native_fixture_build import NativeProgram, WARNINGS


test_visual_owner_time_and_lifetime = NativeProgram(
    ('tests/rendering/presentation/visual_state.cpp',),
    includes=('upstream/runtime/runtime/include', 'upstream/runtime/host'),
    flags=('-O2', '-pthread', *WARNINGS, '-ffp-contract=off', '-fsanitize=undefined', '-fno-sanitize-recover=all'),
    timeout=60,
).test(timeout=10)

# Linux linker observers count work, without enforcing a machine-specific time.
if sys.platform == 'linux':
    test_interval_angles_are_not_repeated_for_each_sample = NativeProgram(
        ('tests/rendering/presentation/visual_interval_bench.cpp',),
        includes=('upstream/runtime/runtime/include',),
        flags=('-O2', '-pthread', *WARNINGS, '-ffp-contract=off', '-DAT1_COUNT_INTERVAL_ARCS',
               '-fno-builtin-acos', '-fno-builtin-atan2f'),
        link=('-Wl,--wrap=acos,--wrap=atan2f',),
    ).test(args=(4, 'both'), timeout=10)
