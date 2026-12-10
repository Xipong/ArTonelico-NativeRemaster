"""Compiled scene intent preserves opacity, coverage ordering and native depth."""
from native_fixture_build import NativeProgram, WARNINGS


test_native_pc_material_pixels = NativeProgram(
    ('tests/rendering/materials/native_pc_material_cpu.cpp',),
    includes=('upstream/runtime/runtime/src/render/gpu',),
    flags=('-O2', *WARNINGS),
    compiler='g++',
    sanitize_env='AT1_UI_SANITIZE',
    timeout=60,
).test(expect=('PASS',))
