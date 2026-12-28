"""Static ELF parsing stays inside file and EE RAM bounds."""
import os
from pathlib import Path
from native_fixture_build import runtime_core, NativeProgram, ROOT, run_native


def test_recompiler_elf_bounds(tmp_path):
    runtime = Path(os.environ.get('AT1_RUNTIME', ROOT / 'upstream/runtime')).resolve()
    flags = ('-fsanitize=address,undefined', '-fno-sanitize-recover=all') if os.environ.get('AT1_ELF_SANITIZE') else ()
    exe = NativeProgram(
        ('tests/runtime/recompiler_elf_bounds.cpp', runtime_core() / 'recomp/elf.cpp'),
        includes=(runtime_core() / 'recomp', runtime / 'runtime/include'), flags=('-O1', *flags), timeout=180,
    ).build(tmp_path / 'elf-bounds')
    run_native(exe, timeout=60, expect=('recompiler ELF bounds: 0 failed',))
