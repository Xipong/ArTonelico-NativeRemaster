"""Compare retained texel programs to independent RGBA expansion and atlas coverage."""
import pytest

from native_fixture_build import NativeProgram, WARNINGS, run_native


texture_program = NativeProgram(
    ('tests/rendering/textures/native_texture_program_cpu.cpp',),
    includes=('upstream/runtime/runtime/include', 'upstream/runtime/runtime/src/render/gpu', 'native'),
    flags=('-O2', *WARNINGS, '-pthread'), compiler='g++', sanitize_env='AT1_UI_SANITIZE', timeout=180,
).fixture()


@pytest.mark.parametrize("case", ["formats", "atlas", "lifetime", "allocation-retry", "palette-programs", "palette-coverage"])
def test_native_texture_program(texture_program, case):
    run_native(texture_program, case, expect=(f'PASS {case}',), timeout=60)
