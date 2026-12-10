"""Compare stock and installed field source owners at identical CPU boundaries."""
import os
from pathlib import Path

import pytest
from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, WARNINGS, run_native


def compare_field(tmp_path, name, groups, boundary, marker, *, installed_groups=None,
                  installed_owner=None, timeout=90):
    elf = Path(os.environ.get('AT1_ELF', Path(__file__).resolve().parents[2] / 'game-data/boot.elf'))
    if not elf.is_file() or any(not os.getenv(key) for key in ('AT1_GENERATED', 'AT1_TRANSLATOR', 'AT1_ENTRIES')):
        pytest.skip('authenticated retail translation required')
    stock = tmp_path / 'stock'
    if installed_groups:
        # Some stock helpers disappear entirely when the native owner takes over.
        emit_fixture(stock, groups, namespace='installed_raw', boundary=boundary, elf=elf)
        stock = None
    installed = emit_fixture(tmp_path / 'installed', installed_groups or groups, namespace='installed',
                             boundary=boundary, modes=('resource',), elf=elf, raw_output=stock)
    if installed_owner:
        assert installed_owner in installed.read_bytes()

    program = NativeProgram((f'tests/input/native_{name}_cpu.cpp',),
        includes=(tmp_path, tmp_path / 'installed', 'native', 'upstream/runtime/runtime/include',
                  'upstream/runtime/engine/include'),
        flags=('-O2', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-unused-parameter', '-ffp-contract=off',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all'), compiler='clang++', timeout=90)
    run_native(program.build(tmp_path / name), elf, timeout=timeout, expect=(marker,))
