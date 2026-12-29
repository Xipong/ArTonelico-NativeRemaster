"""Production IOP read bounds and transactional descriptor restore."""
import os
import pytest
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, run_native


@pytest.mark.parametrize("case", [
    pytest.param("read_bound", id="read-bound"),
    pytest.param("file_state", id="file-state"),
])
def test_iop_file_io(tmp_path, case):
    binary = NativeProgram(
        (f'tests/runtime/iop_{case}_cpu.cpp', 'upstream/runtime/core/runtime/src/iop/io.cpp'),
        includes=('upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
        flags=('-O2', *WARNINGS, *SECTIONS, *(
            ('-fno-omit-frame-pointer',) if os.environ.get('AT1_FILE_IO_SANITIZE') == '1' else ())),
        link=('-Wl,--gc-sections',), compiler='g++', sanitize_env='AT1_FILE_IO_SANITIZE', timeout=180,
    ).build(tmp_path / ('iop-' + case.replace('_', '-')))
    run_native(binary, timeout=60)
