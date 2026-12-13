"""Both level-four Dive Shop conversations can precede the first inn stay."""
import os
from pathlib import Path
import struct
import sys

import pytest

from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, ROOT, run_native

sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import parse_evd


def test_install_scripts():
    installed = os.environ.get('AT1_INSTALLED_GAME_DATA') or os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not installed:
        pytest.skip('installed Japanese EVD files required')
    source = Path(installed) / 'assets/rpk/Event'
    # Each inn alternative grants one crystal, then enters the targeted
    # Install menu with the heroine and the first-time or follow-up script.
    for event, heroine, mode in [(954, 1, 0), (956, 2, 0), (859, 1, 1), (860, 2, 1)]:
        script = parse_evd((source / f'{event}.evd').read_bytes()).command_blocks[0]
        words = struct.unpack(f'<{len(script) // 4}I', script)
        assert words.count(0x7ffff054) == words.count(0x7ffff053) == 4
        for branch in range(4):
            start = 43 + branch * (74 if mode else 76)
            assert words[start:start + 3] == (0x7ffff054, 226, 1)
            assert words[start + 9:start + 12] == (0x7ffff053, heroine, mode)


def test_install_events_at_inn(raw_aot, tmp_path):
    # Event index, predicates, launch, history, menu unlock and GAMEFILE.
    spans = [
        (0x19615c, 0x196184), (0x1963f4, 0x1971bc), (0x197214, 0x19740c),
        (0x1974b8, 0x1974e0), (0x1977f0, 0x197818), (0x1978c0, 0x1978ec),
        (0x197a18, 0x198134), (0x1985a8, 0x1985d0), (0x18b334, 0x18b50c),
        (0x186c88, 0x186cd8), (0x18618c, 0x1861a8), (0x312568, 0x3125f4),
        (0x13b494, 0x13b584), (0x13b708, 0x13b85c), (0x13b350, 0x13b380),
        (0x13c7b0, 0x13c804), (0x3d5acc, 0x3d5b7c),
    ]
    emit_fixture(tmp_path / 'installed', {'execute': spans}, namespace='installed',
                 boundary='game_service', modes=('resource',), raw=raw_aot, raw_output=tmp_path / 'stock')
    program = NativeProgram(
        sources=('tests/install_events.cpp',),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
        compiler='g++', flags=('-O1', '-Wno-attributes', '-mavx2'),
    ).build(tmp_path / 'installation')
    run_native(program, os.environ['AT1_ELF'])
