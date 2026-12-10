"""Authored curves at nonintegral visual times, independent of EE frequency."""
from native_fixture_build import NativeProgram, WARNINGS


test_authored_animation_at_arbitrary_output_rates = NativeProgram(
    ('tests/rendering/geometry/continuous_animation_cpu.cpp',),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
    flags=('-mavx2', '-pthread', '-O2', *WARNINGS, '-Wno-misleading-indentation'),
    compiler='g++',
    compiler_env='AT1_VISIBILITY_CXX',
).test(timeout=60)
