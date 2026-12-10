"""Execute registered production sysclib handlers against independent byte oracles."""
import json
from native_fixture_build import NativeProgram, SECTIONS, run_native


sysclib = NativeProgram(
    ('tests/runtime/native_sysclib_cpu.cpp',),
    includes=('upstream/runtime/runtime/include', 'native', 'upstream/runtime/runtime/src'),
    flags=('-O2', *SECTIONS), link=('-Wl,--gc-sections',),
    compiler='g++', sanitize_env='AT1_SYSCLIB_SANITIZE',
).fixture()


def test_native_sysclib_handlers(sysclib):
    result = json.loads(run_native(sysclib).stdout)
    assert result['checks'] >= 10000
    assert (result['allocations_per_native_call'] == result['hardware_reads_per_native_call']
            == result['hardware_writes_per_native_call'] == 0)
