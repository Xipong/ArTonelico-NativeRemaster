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
    assert [rows[i]['name'] for i in range(85, 92)] == [f'movie/op/OP_roll{i}.sfd' for i in range(1, 8)]
    assert [rows[i]['name'] for i in range(94, 97)] == [f'movie/ed/ending{i}.sfd' for i in (20, 31, 34)]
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
