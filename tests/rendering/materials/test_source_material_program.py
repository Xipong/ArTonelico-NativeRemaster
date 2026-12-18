"""The retained material compiler preserves the preexisting source operand ABI."""
import pytest

from native_fixture_build import NativeProgram, WARNINGS, run_native

material_program = NativeProgram(
    ('tests/rendering/materials/source_material_program_cpu.cpp',),
    includes=('upstream/runtime/runtime/include', 'upstream/runtime/runtime/src',
              'upstream/runtime/runtime/src/render/gpu', 'native'),
    flags=('-O2', *WARNINGS, '-pthread'), compiler='g++', sanitize_env='AT1_UI_SANITIZE', timeout=180,
).fixture()


@pytest.mark.parametrize("case", ["operands", "mip-edges", "identity"])
def test_source_material_program(material_program, case):
    run_native(material_program, case, timeout=60, expect=(f'PASS {case}',))
