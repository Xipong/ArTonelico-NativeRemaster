"""Packet-free, read-only AT_ENCOUNT source contract, not a renderer acceptance."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_prepared_encounter_source = NativeProgram(
    ('tests/encounter_source_cpu.cpp', 'upstream/runtime/runtime/src/at1_encounter_gauge.cpp'),
    includes=('native', 'upstream/runtime/runtime/include'),
    flags=('-O1', '-g', *WARNINGS, '-Wno-misleading-indentation', *SANITIZERS), compiler='g++',
).test(environment={'ASAN_OPTIONS': 'detect_leaks=0'}, timeout=60)
