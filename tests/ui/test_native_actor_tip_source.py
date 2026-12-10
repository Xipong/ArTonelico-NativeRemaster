"""Actor layout publishes one completed native tip under its exact source owner."""
from native_fixture_build import NativeProgram, SANITIZERS


test_native_actor_tip_source = NativeProgram(
    ('tests/ui/native_actor_tip_source_cpu.cpp',),
    includes=('native', 'upstream/runtime/runtime/include'),
    flags=('-O1', '-g', *SANITIZERS), compiler='g++', timeout=60,
).test(environment={'ASAN_OPTIONS': 'detect_leaks=0'})
