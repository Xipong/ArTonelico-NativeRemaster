"""Compare retail interaction selection and the installed source owner at the caller."""
import os
from pathlib import Path

import pytest
from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, WARNINGS, run_native


def test_native_field_interaction_actual_aot(tmp_path):
    elf = Path(os.environ.get('AT1_ELF', 'game-data/boot.elf'))
    if not elf.is_file() or any(not os.getenv(key) for key in ('AT1_GENERATED', 'AT1_TRANSLATOR', 'AT1_ENTRIES')):
        pytest.skip('authenticated retail translation required')
    # The selector's helpers and the real caller stay in the original program.
    # Only the selection call crosses to the installed resource owner.
    selector = (0x1c7934, 0x1c7c48)
    emit_fixture(tmp_path / 'stock', {
        'run': [
            (0x19a100, 0x19a10c),
            (0x19c714, 0x19c740),
            (0x1af0a8, 0x1af104),
            (0x1b23a8, 0x1b23e4),
            (0x1b2df8, 0x1b2e38),
            (0x1b4ffc, 0x1b5034),
            (0x1c50c4, 0x1c50e4),
            selector,
            (0x1c7d64, 0x1c7fd0),
            (0x3cabc8, 0x3caf60),
            (0x3cb090, 0x3cb0a8),
            (0x3cd168, 0x3cd330),
        ],
        'caller': [(0x1c1138, 0x1c11ac)],
    }, namespace='oracle', boundary='interaction_call', elf=elf)
    installed = emit_fixture(tmp_path / 'installed', {'run': [selector]}, namespace='installed',
                             boundary='interaction_call', modes=('resource',), elf=elf)
    assert b'ps2::at1_field_interaction::confirm(c);' in installed.read_bytes()

    program = NativeProgram(('tests/input/native_field_interaction_cpu.cpp',),
        includes=(tmp_path, tmp_path / 'installed', 'native', 'upstream/runtime/runtime/include',
                  'upstream/runtime/engine/include'),
        flags=('-O2', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-unused-parameter', '-ffp-contract=off',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all'), compiler='clang++', timeout=90)
    run_native(program.build(tmp_path / 'interaction'), elf, timeout=120, expect=('field interaction PASS',))
