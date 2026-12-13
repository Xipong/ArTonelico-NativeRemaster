"""A trading card can unlock the Ocarina before Misha's level-nine request."""
import os
from pathlib import Path
import struct
import sys

import pytest

from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, ROOT, run_native

sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import parse_evd


def test_ocarina_scripts():
    installed = os.environ.get('AT1_INSTALLED_GAME_DATA') or os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not installed:
        pytest.skip('installed Japanese EVD files required')
    source = Path(installed) / 'assets/rpk/Event'
    # The request gives the recipe. Either handover takes one Ocarina.
    for event, operation, item in [(973, 0x54, 581), (974, 0x55, 110), (975, 0x55, 110)]:
        script = parse_evd((source / f'{event}.evd').read_bytes())
        assert script.command_blocks[1] == struct.pack('<4I', 0x7ffff000 + operation, item, 1, 0x7ffff03f)


def test_ocarina_handover(raw_aot, tmp_path):
    # Card draw with the original RNG, inventory, first craft, Talk Matters,
    # story predicates, event dispatch, Dive node and GAMEFILE routines.
    spans = [
        (0x18446c, 0x1846f0), (0x3d5f00, 0x3d5f58), (0x3d0538, 0x3d0584),
        (0x3151e0, 0x315268), (0x31fcf8, 0x31fd20), (0x31aba0, 0x31aca0),
        (0x2d76f4, 0x2d77cc), (0x2d9204, 0x2d924c), (0x18a94c, 0x18aa0c),
        (0x326da0, 0x327678), (0x3276cc, 0x327874), (0x18abe4, 0x18b16c),
        (0x2ee268, 0x2ee310), (0x2ee408, 0x2ee4e4), (0x2ee54c, 0x2ee74c),
        (0x19615c, 0x196184), (0x1963f4, 0x1971bc), (0x197214, 0x19740c),
        (0x1974e0, 0x197508), (0x197898, 0x1978ec), (0x197a18, 0x198134),
        (0x1985a8, 0x1985d0), (0x18b334, 0x18b50c), (0x186c88, 0x186cd8),
        (0x18618c, 0x1861a8), (0x13b494, 0x13b584), (0x13b708, 0x13b85c),
        (0x13b350, 0x13b380), (0x13c7b0, 0x13c804), (0x3d5acc, 0x3d5b7c),
    ]
    emit_fixture(tmp_path / 'installed', {'execute': spans}, namespace='installed',
                 boundary='game_service', modes=('resource',), raw=raw_aot, raw_output=tmp_path / 'stock')
    program = NativeProgram(
        sources=('tests/ocarina_event.cpp',),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
        compiler='g++', flags=('-O1', '-Wno-attributes', '-mavx2'),
    ).build(tmp_path / 'ocarina')
    run_native(program, os.environ['AT1_ELF'])
