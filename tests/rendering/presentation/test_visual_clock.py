"""Simulation, frame cap and visual time under the same synthetic host clock."""
from native_fixture_build import NativeProgram, WARNINGS, runtime_core

test_absolute_time_and_stalls = NativeProgram(
    (runtime_core() / 'tests/simulation_clock.cpp',),
    includes=('upstream/runtime/host',), flags=WARNINGS,
).test(timeout=10)
