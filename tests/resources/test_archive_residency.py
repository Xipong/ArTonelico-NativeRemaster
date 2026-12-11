"""Exercise the mounted archive owner with controlled reads and validation."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_admitted_file_source_and_request_lifetime = NativeProgram(
    ('tests/resources/installed_file_source_cpu.cpp',),
    includes=('native',),
    flags=('-O2', '-pthread', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=90,
).test()


test_archive_residency_and_concurrent_leases = NativeProgram(
    ('tests/resources/archive_residency_cpu.cpp',),
    includes=('native',),
    flags=('-O2', '-pthread', *WARNINGS, *SANITIZERS),
    compiler='g++',
    timeout=90,
).test()


test_archive_retirement_does_not_hold_other_readers = NativeProgram(
    ('tests/resources/archive_retirement_cpu.cpp',),
    includes=('native',),
    flags=('-O2', '-pthread'),
    compiler='g++',
    link=('-Wl,--wrap=_ZdlPv,--wrap=_ZdlPvm',),
    timeout=90,
).test(timeout=15)
