"""Simulation, frame cap and visual time under the same synthetic host clock."""
from native_fixture_build import NativeProgram, WARNINGS

test_absolute_time_and_stalls = NativeProgram(
    ('tests/rendering/presentation/simulation_clock_cpu.cpp',),
    includes=('upstream/runtime/host',), flags=WARNINGS,
).test(timeout=10)
