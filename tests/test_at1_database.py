"""Typed live records and the installed, non-overlapping database banks."""
import hashlib
import os
from pathlib import Path
import struct
import sys

from unittest import SkipTest
from native_fixture_build import NativeProgram, ROOT, WARNINGS, run_native

sys.path.insert(0, str(ROOT / 'tools'))
import program_image
from at1_iso_root import ELF_SHA256


database = NativeProgram(('tests/at1_database_cpu.cpp',), includes=('native',), flags=WARNINGS).fixture()


def test_independent_tables_without_ee_or_image(database):
    run_native(database, '--local', drop_prefixes=('AT1_',))


def test_database_views_and_bank_extents(database):
    actual = {}
    for line in run_native(database).stdout.splitlines():
        bank, start, length = line.split()
        path = 'localization/ja/ui.at1strings' if bank == 'strings' else f'database/{bank}.at1db'
        actual.setdefault(path, []).append((int(start), int(length)))
    assert {path: tuple(spans) for path, spans in actual.items()} == {
        path: spans for path, spans in program_image._BANKS.items() if path.endswith(('.at1db', '.at1strings'))}


def test_database_recipe_links_and_item_selector(database, tmp_path):
    path = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not path.is_file():
        raise SkipTest('requires the pinned Japanese retail image')
    image = path.read_bytes()
    assert hashlib.sha256(image).hexdigest() == ELF_SHA256
    banks = program_image.split(image)
    # Only compact banks plus the speaker and reward lookups from the complement.
    # Do not publish the image, its complement or a guest allocation to C++.
    parts = [banks[f'database/{name}.at1db'] for name in
             ('skills', 'enemies', 'crystals', 'songs', 'items', 'cards', 'recipes')]
    parts.extend((banks['localization/ja/ui.at1strings'], image[0x7bcfa8:0x7bd038],
                  image[0x7bd0b0:0x7bd0c4], image[0x97ab60:0x97ab88]))
    paths = [tmp_path / str(i) for i in range(len(parts))]
    for target, payload in zip(paths, parts, strict=True):
        target.write_bytes(payload)
    result = run_native(database, *paths, drop_prefixes=('AT1_',), cwd=tmp_path)
    # Some blank song slots point outside the installed UI pools. All and
    # only the non-empty descriptions must resolve back to the same source.
    songs = struct.iter_unpack('<132xI8x', banks['database/songs.at1db'])
    assert [tuple(map(int, row.split())) for row in result.stdout.splitlines()] == [
        (i, ref) for i, (ref,) in enumerate(songs) if image[ref - 0xff000]]

    def read(address, fmt):
        return struct.unpack_from('<' + fmt, image, address - 0xff000)
    # 2d7768 and 2d77cc: the family selector and twelve distinct name paths.
    assert read(0x896e40, '13H') == (0, 20, 49, 61, 95, 119, 191, 226, 566, 674, 798, 826, 925)
    assert read(0x896e60, '12H') == tuple(range(12))
    assert read(0xa3bdc0, '12I') == (
        0x2d7824, 0x2d7838, 0x2d784c, 0x2d7860, 0x2d7870, 0x2d7884,
        0x2d789c, 0x2d78b0, 0x2d78cc, 0x2d78dc, 0x2d78f8, 0x2d7914)
    # 18895c scans 24-byte rows up to a signed -1 product, not up to
    # the 566-item safety limit. Last row is a marker, not a 109th recipe.
    assert read(0x188960, '4I') == (0x3c0f0071, 0x25ea2fa0, 0x240b0018, 0x240cffff)
    # 188a20 loads variant n through t7 = selected record + n*4, lw v0,8(t7).
    # The return epilogues and the rename caller leave t7 intact until sprintf.
    assert read(0x188a68, '4I') == (0x00117880, 0x01e27821, 0x10000009, 0x8de20008)
    assert read(0x188a98, '6I') == (0xdfb00000, 0xdfb10008, 0xdfb20010, 0xdfbf0018, 0x03e00008, 0x27bd0020)
    assert read(0x2d8490, '7I') == (0x0c062288, 0x0240202d, 0xdfb00000, 0xdfb10008,
                                    0xdfb20010, 0xdfbf0018, 0x03e00008)
    assert read(0x3157ec, '11I') == (0x8624708a, 0x0c0b60d4, 0x86257512, 0x0040302d, 0x3c100002,
                                     0x3610f52a, 0x02b08021, 0x0200202d, 0x3c0500a6, 0x0c0f5a46, 0x24a5fbd8)
    rows = list(struct.iter_unpack('<5h2x3I', banks['database/recipes.at1db'][:109 * 24]))
    assert rows.pop() == (-1, 0, 0, 0, 0, 0, 0, 0)
    assert rows[0][:5] == (10, 104, 101, -1, -1)
    assert rows[2][:5] == (99, 61, 226, -1, -1)
    products = [row[0] for row in rows]
    cards = [product for product, in struct.iter_unpack('<8xI4x', banks['database/cards.at1db'][:108 * 16])]
    assert len(set(products)) == 108 and sorted(products) == sorted(cards) and products != cards
    assert cards[581 - 566] == 110  # Ocarina card
    for row in rows:
        assert all(-1 <= ingredient < 566 for ingredient in row[1:5])
        assert all(0x100000 <= name < 0x100000 + 0x97a6b8 for name in row[5:])
