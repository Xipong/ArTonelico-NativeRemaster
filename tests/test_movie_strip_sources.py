"""Retail movie metadata/descriptor evidence, without playback or a graphics device."""
from fractions import Fraction
import os
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import inspect_movie_strip_sources as movie


def test_retail_movie_strip_descriptors():
    path = os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    if not path:
        pytest.skip('set AT1_ELF to the pinned retail executable')
        return
    data = Path(path).read_bytes()
    assets = os.environ.get('AT1_MOVIE_STRIP_ASSETS')
    report = movie.inspect(data, Path(assets) if assets else None)
    assert report['gif_prim'] == '0x156'
    rows = {row['record']: row for row in report['movies']}
    assert rows[35]['name'] == 'movie/AT_OP01.sfd'
    assert [(rows[i]['name'], rows[i]['option_word']) for i in (42, 72)] == [
        ('movie/csl/MLV1.sfd', '0x00000000'), ('movie/cs/OSV1.sfd', '0x00000000')]
    assert [rows[i]['name'] for i in range(85, 92)] == [f'movie/op/OP_roll{i}.sfd' for i in range(1, 8)]
    assert [rows[i]['name'] for i in range(94, 97)] == [f'movie/ed/ending{i}.sfd' for i in (20, 31, 34)]
    assert [(rows[i]['name'], rows[i]['option_word']) for i in (97, 98)] == [
        ('movie/event/syu_OP.sfd', '0x00010000'), ('movie/event/syu_OP2.sfd', '0x00010000')]
    for record, row in rows.items():
        small = 85 <= record <= 92
        assert row['decoded_size'] == ([320, 224] if small else [640, 448])
        assert row['strip_count'] == len(row['strips']) == (20 if small else 40)
        assert not row['alternate_alpha']
        step = (32 if small else 16) * 16
        uv = [[4, 4], [260, 3588]] if small else [[8, 8], [264, 7176]]
        for i, strip in enumerate(row['strips']):
            assert strip == {'xy16': [[i * step, 0], [(i + 1) * step, 448 * 16]],
                             'uv16': uv, 'rgba': [128] * 4, 'material': 6}
        if assets:
            assert row['mpeg_header']['offset'] == (12318 if record in (93, 100) else 10270)
    assert report['shifted_non_neutral_control'] == {
        'xy16': [[752, 272], [880, 7440]], 'uv16': [[8, 4], [264, 3588]],
        'rgba': [1, 2, 3, 64], 'material': 6,
    }
    # Straight bilinear with no sampled-rect clamp has an independent witness
    # on the final covered GS column of the 2x roll: U=15.75 => 25% from x=16.
    roll = rows[85]['strips'][0]
    u0, u1 = (point[0] for point in roll['uv16'])
    u = Fraction(u0, 16) + Fraction(31, 32) * Fraction(u1 - u0, 16)
    assert u == Fraction(63, 4)
    assert int(u) == 15  # nearest does not read the padding here
    assert (u - Fraction(1, 2)) - 15 == Fraction(1, 4)
    with pytest.raises(ValueError, match='exact SLPS-25604'):
        movie.inspect(data[:-1] + bytes([data[-1] ^ 1]))


def test_mpeg_metadata_refuses_missing_or_truncated_header(tmp_path):
    path = tmp_path / 'not-a-sequence.sfd'
    path.write_bytes(b'prefix\x00\x00\x01\xb3\x28')
    with pytest.raises(ValueError, match='no bounded MPEG sequence header'):
        movie.sequence(path)


def test_complete_retail_sfd_catalog():
    path = os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    if not path:
        pytest.skip('set AT1_ELF to the pinned retail executable')
        return
    assets = os.environ.get('AT1_MOVIE_STRIP_ASSETS')
    catalog = movie.inspect(Path(path).read_bytes(), Path(assets) if assets else None,
                            all_records=True)['source_catalog']
    records = catalog['records']
    assert catalog['record_count'] == 104 and catalog['unique_keys'] == 102
    assert [r['record'] for r in records] == list(range(104))
    assert len({r['name'].upper() for r in records}) == catalog['unique_keys']
    assert {r['record'] for r in records if r['option_word'] == '0x00000100'} == {93, 100, 102}
    assert {r['record'] for r in records if int(r['option_word'], 16) & 0x01000000} == {8, 14, 16, 17, 18}
    assert sum(r['count'] for r in catalog['profiles']) == 104
    if assets:
        assert all(r['mpeg_header'] for r in records)
        assert {(r['option_word'], tuple(r['scale_xy']), tuple(r['mpeg_size'])): r['count']
                for r in catalog['profiles']} == {
            ('0x00000000', (1.0, 1.0), (640, 448)): 51,
            ('0x00000000', (2.0, 2.0), (320, 224)): 32,
            ('0x00000100', (1.0, 1.0), (640, 448)): 3,
            ('0x00010000', (1.0, 1.0), (640, 448)): 3,
            ('0x00010000', (2.0, 2.0), (320, 224)): 10,
            ('0x01000000', (2.0, 2.0), (320, 448)): 2,
            ('0x01000000', (4.0, 4.0), (160, 224)): 1,
            ('0x01010000', (2.0, 2.0), (320, 448)): 2,
        }
