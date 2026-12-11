"""Retained readers see complete publications without blocking writers or owners."""
from native_fixture_build import NativeProgram, WARNINGS


test_retained_publication_readers = NativeProgram(
    ('tests/runtime/published_lease_cpu.cpp',),
    includes=('upstream/runtime/runtime/include',),
    flags=('-O2', '-pthread', *WARNINGS), sanitize_env='AT1_UI_SANITIZE',
).test(expect=('PUBLISHED_LEASE PASS',), timeout=30)
