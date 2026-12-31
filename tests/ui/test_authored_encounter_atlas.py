"""Retail encounter atlas identity and indexed color decoding."""
from pathlib import Path
import struct
import sys
import pytest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
sys.path.insert(0,str(ROOT/'tests'))
from install_rpk_assets import ARCHIVE_BYTES
import program_image
from retail_test_inputs import private_path
from aot_stage import require_retail_elf
from artonelico_resources import read_elf_index, read_fp_index, decompress_lzr
from compare_battle_typography import decode_linear_indexed


def test_retail_encounter_atlas_binding():
    data = private_path('game-data/retail-2f0a3fe2-components', 'AT1_INSTALLED_TEST_DATA', 'AT1_INSTALLED_GAME_DATA')
    if data is None:
        pytest.skip('requires installed game data or AT1_PRIVATE_ROOT')
    pack_path = data / 'assets/rpk/fpack/map.fp'
    if not pack_path.is_file():
        pytest.skip('requires the installed retail map FP')
    retail = require_retail_elf(program_image.read_directory(data))
    # Independent source lookup through original indexes, not our C++ loader
    # offset, a texture handle, or matching the dimensions of another atlas.
    roots = read_elf_index(retail, ARCHIVE_BYTES)
    root, = [r for r in roots if r.name=='fpack/map.fp']
    member = read_fp_index(retail, 0x3febd0-0xff000, 8, root.size)[3]
    assert member.name=='res/TIM/map/AT_ENCOUNT.tm2.lzr'
    assert struct.unpack_from('<III',retail,0x40f284-0xff000)==(24,0x636301,0x94b7c8)
    assert retail[0x94b7c8-0xff000:].startswith(member.name.removesuffix('.lzr').encode()+b'\0')
    with pack_path.open('rb') as source:
        source.seek(member.offset)
        mat = decompress_lzr(source.read(member.size),maximum_size=33856)
    rgba,w,h = decode_linear_indexed(mat)
    assert (w,h)==(256,128)
    assert len(rgba)==w*h*4
    assert any(rgba[3::4]), 'retail encounter atlas is entirely transparent'
