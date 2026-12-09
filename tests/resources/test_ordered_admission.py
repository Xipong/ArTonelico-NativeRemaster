"""Exercise the shared admission executor without proprietary game assets."""
from native_fixture_build import NativeProgram, WARNINGS


test_ordered_parallel_admission = NativeProgram(
    ('tests/resources/ordered_admission_cpu.cpp',),
    includes=('native',),
    flags=('-O2', *WARNINGS, '-pthread'),
    compiler='g++',
    timeout=60,
).test(timeout=15)
