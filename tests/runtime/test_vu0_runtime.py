"""Exercise the same VIF/VU0 binary in a fresh process for every input."""
import pytest
from native_fixture_build import NativeProgram, ROOT, SECTIONS, run_native, runtime_core

RUNTIME = ROOT / 'upstream/runtime/runtime'
vu0 = NativeProgram(
    ('tests/runtime/vu0_runtime_cpu.cpp', runtime_core()/'runtime/src/ee/vu0_micro.cpp',
     RUNTIME/'src/vif.cpp', RUNTIME/'src/graphics_sync.cpp'),
    (RUNTIME/'include', RUNTIME/'src', 'native', RUNTIME.parent/'engine/include'),
    ('-O1', '-ffp-contract=off', *SECTIONS, '-pthread'), link=('-Wl,--gc-sections',),
    compiler='clang++',
).fixture()


@pytest.mark.parametrize('case', ['arithmetic', 'branch', 'q', 'replacement', 'control', 'unpack'])
def test_vu0_runtime(vu0, case):
    result = run_native(vu0, case)
    assert result.stdout.strip() == case + ' PASS'
