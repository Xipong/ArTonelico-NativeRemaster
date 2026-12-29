"""Authored local Qmap records publish exact bytes and refresh their mesh."""
from native_fixture_build import runtime_core, NativeProgram, SECTIONS


test_qmap_local_record_publication = NativeProgram(
    ('tests/rendering/geometry/qmap_local_record_cpu.cpp', runtime_core() / 'runtime/src/ee/memory.cpp'),
    includes=('upstream/runtime/runtime/include', 'native', 'upstream/runtime/engine/include',
              'upstream/runtime/runtime/src'),
    flags=('-O2', '-ffp-contract=off', '-Wall', '-Wextra', '-Werror',
           '-fsanitize=address,undefined', '-fno-sanitize-recover=all', *SECTIONS),
    link=('-Wl,--gc-sections',),
    compiler='clang++',
    timeout=120,
).test(expect=('qmap local records: exact',),
       environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
