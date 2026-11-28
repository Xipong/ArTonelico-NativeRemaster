"""Retail batch replay: rightward affine, same-target order and unmodified 4:3."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import json
import os

import pytest
from test_pc_scene_portrait_atomic import ROOT, run_scene_fixture

sys.path.insert(0, str(ROOT / 'tools'))
from compare_battle_typography import EXTENT_SHA, decode_linear_indexed  # noqa: E402
from artonelico_resources import decompress_lzr  # noqa: E402


@pytest.mark.parametrize('key,frame,start,stop,cards', [
    ('AT1_BATTLE_FULL_TRACE', 31660, 446, 535, 3),
    ('AT1_BATTLE_TRACE', 27998, 523, 611, 1),
])
def test_retail_battle_scene_order(tmp_path, key, frame, start, stop, cards):
    if not os.getenv(key) or not os.getenv('AT1_RPK'):
        pytest.skip(f'supply authenticated retail inputs {key} and AT1_RPK')
    np = pytest.importorskip('numpy')
    with Path(os.environ['AT1_RPK']).open('rb') as f:
        f.seek(1256851456)
        packed = f.read(10267)
    assert hashlib.sha256(packed).hexdigest() == EXTENT_SHA
    atlas, w, h = decode_linear_indexed(decompress_lzr(packed, maximum_size=2 * 1024 * 1024))
    assert (w, h) == (256, 128)
    (tmp_path / 'jp-atlas.rgba').write_bytes(atlas)

    with Path(os.environ[key]).open() as stream:
        raw = (json.loads(text[len('[gs-raw] '):]) for text in stream if text.startswith('[gs-raw] '))
        draws = [d for d in raw if d['render_frame'] == frame and start <= d['primitive'] < stop]
    assert [d['primitive'] for d in draws] == list(range(start, stop))
    tex0 = 0x20059485e13136c0 if cards == 3 else 0x20058505e1b12000
    fields = ('frame', 'scissor', 'xyoffset', 'tex0', 'test', 'zbuf', 'pabe', 'fba', 'colclamp', 'scanmsk')
    assert {tuple(d[k] for k in fields) for d in draws} == {
        (0x10a008c, 0x1bf0000027f0000, 0x720000006c00, tex0, 0x30000, 0x10a000118, 0, 0, 1, 0),
    }
    assert {p['xyz'][2] for d in draws for p in d['vertices']} == {0}
    right = 0
    rows = []
    for d in draws:
        a, b = d['vertices']
        assert a['rgba'] == b['rgba'] and d['tex1'] == d['clamp'] == 0
        assert (d['attr'], d['alpha'] & 255) in ((0x156, 0x44), (0x46, 0x48))
        rgba = int.from_bytes(bytes(a['rgba']), 'little')
        x, y = (a['xyz'][0] - 1728*16, a['xyz'][1] - 1824*16)
        x2, y2 = (b['xyz'][0] - 1728*16, b['xyz'][1] - 1824*16)
        right = max(right, x2)
        rows.append((d['attr'], rgba, x, y, x2, y2, *a['uv'], *b['uv']))
    assert sum(r[0] == 0x156 and r[6:8] == (920, 1720) and 0 <= r[3] < 448*16 for r in rows) == cards
    (tmp_path / 'draws.txt').write_text(f'{tex0}\n' + ''.join(' '.join(map(str, row))+'\n' for row in rows))
    run_scene_fixture(tmp_path, 'pc_scene_battle_hud_order_wgpu.cpp',
                      tmp_path / 'jp-atlas.rgba', tmp_path / 'draws.txt', tmp_path)

    def read(mode, height):
        return np.fromfile(tmp_path / f'{mode}.rgba', np.uint8).reshape(height, 1280, 4)[..., :3]

    original, moved, bad_order = (read(i, 720) for i in range(3))
    bg = np.array([37, 57, 66], dtype=np.uint8)
    dx = min(106, 735-right//16)*3//2
    assert dx == (159 if cards == 3 else 42)
    assert np.count_nonzero(np.any(original != bg, axis=2)) > 25_000
    assert np.all(original[:, -dx:] == bg), 'the complete group fits after translation'
    expected = np.roll(original, dx, axis=1)
    error = np.abs(expected.astype(np.int16) - moved)
    differences = np.count_nonzero(np.any(error > 1, axis=2))
    assert differences == 0, 'integer physical translation must preserve the original glyph samples'
    assert np.all(moved[:, :dx] == bg)
    ordered_pixels = np.count_nonzero(np.any(moved != bad_order, axis=2))
    assert ordered_pixels > 30, 'ordering must affect additive reads'
    print(f'frame={frame} visible_cards={cards} shift={dx}px tie_pixels={differences} order_pixels={ordered_pixels}')
    assert np.array_equal(read(3, 960), read(4, 960)), 'true 4:3 geometry must remain untouched'
    for mode in (5, 6, 7):
        assert np.array_equal(read(mode, 720), original), 'incomplete or untrusted roster must remain at source position'
    typed, typed_moved = read(8, 720), read(9, 720)
    error = np.abs(np.roll(typed, dx, axis=1).astype(np.int16) - typed_moved)
    assert np.max(error) <= 1, 'exact same translation must include typed ink and retained party sprites'
    for mode in (10, 11, 13, 15):
        assert np.array_equal(read(mode, 720), typed), 'late uniform refusal or early prepare must leave the whole group untouched'
    assert np.array_equal(read(12, 720), typed_moved), 'the exact queued 16:9 copy survives a next-source extent change'
    assert np.array_equal(read(14, 720), typed_moved), 'the exact 16:9 handoff retains the whole group'
