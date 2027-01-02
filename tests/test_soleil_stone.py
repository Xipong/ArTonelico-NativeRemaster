"""Memorial field interaction, event admission, saved inventory and Sharing Core."""
import os
from pathlib import Path
import struct
import sys

import pytest

from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, ROOT, run_native

sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import parse_evd
from game_source_bindings import ElfImage
import program_image


def test_memorial_event_sources():
    installed = os.environ.get('AT1_INSTALLED_GAME_DATA') or os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not installed:
        pytest.skip('installed Japanese EVD and field data required')
    source = Path(installed) / 'assets/rpk'
    image = ElfImage(program_image.read_directory(Path(installed)))
    assert image.data.count(struct.pack('<I', 0x7fbef8)) == 1

    def stream(event):
        primary = parse_evd((source / 'Event' / f'{event}.evd').read_bytes()).command_blocks[0]
        return struct.unpack(f'<{len(primary) // 4}I', primary)

    # The flashback returns Lyner to the approach. The follow-up plays line 0
    # (the memorial conversation), not the unused "obtained" line 1.
    assert stream(390)[426:434] == (0x7ffff084, 160, 140, 0, 0x7ffff0a9, 0, 0x7ffff0ab, 0)
    followup = stream(391)
    assert followup[9:11] == (0x7ffff091, 657)
    assert followup[56:59] == (0x7ffff05e, 0, 0)
    assert followup.count(0x7ffff05e) == 1
    assert stream(392)[184:187] == (0x7ffff055, 109, 1)
    # D101_001_08: approach, early pickup and conversation are on flat cells.
    row = 0x405d04
    assert image.cstring(image.u32(row), 64) == b'qvmap/gmd/D101_001_08.gmd\0'
    with (source / 'fpack/qmap_D101_001.fp').open('rb') as pack:
        pack.seek(image.u32(row + 4) * 2048)
        grid = pack.read(image.u32(row + 8))
    width, depth = grid[:2]
    offset = 2
    cells = {}
    for z in range(depth):
        for x in range(width):
            count = grid[offset]
            cells[x, z] = grid[offset + 1:offset + 1 + 4 * count]
            offset += 1 + 4 * count
    assert all(cells[pos] == bytes(4) for pos in [(16, 14), (17, 15), (17, 16)])


def test_memorial_pickup_and_craft(raw_aot, tmp_path):
    # The two sides execute the same retail code. Include the room constructor,
    # actual direction/Confirm tests, one-shot pickup and inventory, event index
    # and predicates, first craft result and save section/checksum routines.
    spans = [
        (0x1b18dc, 0x1b1a08), (0x19c6ac, 0x19c784), (0x1c782c, 0x1c7908), (0x1b3f88, 0x1b3f98),
        (0x1b8ea0, 0x1b920c), (0x1b95f8, 0x1b9650), (0x1b9f4c, 0x1b9fd0),
        (0x1ba0ac, 0x1ba284), (0x19be8c, 0x19bfd4),
        (0x1b23e4, 0x1b2420), (0x1bd9c4, 0x1bda10),
        (0x19a028, 0x19a100), (0x1bdd34, 0x1be8ec), (0x1beb34, 0x1bedbc),
        (0x1c09a8, 0x1c09dc), (0x1c09e4, 0x1c0a84), (0x31aba0, 0x31aca0),
        (0x2d76f4, 0x2d77cc), (0x2d9204, 0x2d924c), (0x18a94c, 0x18aa0c),
        (0x19615c, 0x196184), (0x1963f4, 0x1971bc), (0x197214, 0x19740c),
        (0x197490, 0x197508), (0x197870, 0x197898), (0x197a18, 0x198134),
        (0x1985a8, 0x1985d0), (0x199c28, 0x199cbc), (0x1af104, 0x1af14c),
        (0x186c88, 0x186cd8), (0x18618c, 0x1861a8), (0x18b334, 0x18b50c),
        (0x3151e0, 0x315268), (0x31fcf8, 0x31fd20), (0x13b494, 0x13b584),
        (0x13b708, 0x13b85c), (0x13b350, 0x13b380), (0x13c7b0, 0x13c804),
        (0x3d5acc, 0x3d5b7c),
    ]
    emit_fixture(tmp_path / 'installed', {'execute': spans}, namespace='installed',
                 boundary='game_service', modes=('resource',), raw=raw_aot, raw_output=tmp_path / 'stock')
    program = NativeProgram(
        sources=('tests/soleil_stone.cpp',),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
        compiler='g++', flags=('-O1', '-Wno-attributes', '-mavx2'),
    ).build(tmp_path / 'memorial')
    run_native(program, os.environ['AT1_ELF'])
