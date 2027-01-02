"""Visual review CLI contracts; synthetic images do not contain game content."""
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'review_visual_samples.py'


def write_ppm(path, width, height, rgb, sep=b'\n'):
    path.write_bytes(f'P6\n# capture\n{width} {height}\n255'.encode() + sep + bytes(rgb))


def run(tmp_path, samples, *options, no_pillow=False):
    manifest = tmp_path / 'samples.json'
    manifest.write_text(json.dumps({'samples': samples}), encoding='utf-8')
    env = dict(os.environ)
    command = [sys.executable]
    if no_pillow:
        command.append('-S')
        env.pop('PYTHONPATH', None)
    return subprocess.run([*command, SCRIPT, manifest, *options], env=env,
                          text=True, capture_output=True, timeout=15)


def paired(before='before.ppm', after='after.ppm', **kwargs):
    return {'id': 'case-01', 'match': 'matched', 'before': before, 'after': after,
            'viewport': [1, 0, 5, 3]} | kwargs


def test_reports_authored_and_surround_bands_in_absolute_coordinates(tmp_path):
    # ROI [0,1,6,3] excludes row 0. Left rail stays black. Only one authored
    # row switches from exact black to a near-black band; the right rail clears.
    bright, black, dim = (64, 66, 68), (0, 0, 0), (3, 5, 8)
    def row(inside, right):
        return black + inside * 4 + right
    write_ppm(tmp_path/'before.ppm', 6, 3, row(bright, black) + row(black, black) + row(bright, black))
    write_ppm(tmp_path/'after.ppm', 6, 3, row(bright, black) + row(dim, bright) + row(bright, bright))
    result = run(tmp_path, [paired(roi=[0, 1, 6, 3], intent='fade')])
    assert result.returncode == 0, result.stderr
    report = json.loads(result.stdout)
    assert report['intent'] == 'fade' and report['status'] == 'compared'
    old, new = report['before'], report['after']
    assert old['regions']['inside']['exact_bands']['rows'] == [[1, 2]]
    assert new['regions']['inside']['exact_bands']['rows'] == []
    assert new['regions']['inside']['near_bands']['rows'] == [[1, 2]]
    assert new['regions']['left']['exact_bands']['columns'] == [[0, 1]]
    assert old['inside']['exact_black_fraction'] == .5
    assert new['inside']['exact_black_fraction'] == 0
    assert new['inside']['near_black_fraction'] == .5
    assert new['outside']['exact_black_fraction'] == .5
    change = report['rgb_change']
    assert change['inside']['changed_pixels'] == 4
    assert change['outside']['changed_fraction'] == .5
    assert change['regions']['inside']['max_channel_delta'] == 8


def test_unmatched_and_mismatched_captures_are_not_compared(tmp_path):
    write_ppm(tmp_path/'before.ppm', 1, 1, [0, 0, 0])
    write_ppm(tmp_path/'after.ppm', 2, 1, [0] * 6)
    result = run(tmp_path, [paired(), {'id': 'other', 'match': 'unmatched'}])
    assert result.returncode == 0, result.stderr
    mismatch, unmatched = map(json.loads, result.stdout.splitlines())
    assert mismatch['status'] == 'size_mismatch'
    assert mismatch['size'] == {'before': [1, 1], 'after': [2, 1]}
    assert 'rgb_change' not in mismatch
    assert unmatched == {'schema': 1, 'id': 'other', 'intent': 'unknown',
                         'match': 'unmatched', 'status': 'unmatched'}


def test_ppm_without_pillow_preserves_binary_whitespace(tmp_path):
    # CRLF separator plus a whitespace-valued first channel.
    for name in ('before.ppm', 'after.ppm'):
        write_ppm(tmp_path/name, 1, 1, [10, 0, 0], sep=b'\r\n')
    sample = paired(viewport=[0, 0, 1, 1])
    result = run(tmp_path, [sample], no_pillow=True)
    assert result.returncode == 0, result.stderr
    report = json.loads(result.stdout)
    assert report['before']['inside']['near_black_pixels'] == 0
    assert report['before']['outside']['near_black_fraction'] is None
    assert report['rgb_change']['inside']['changed_pixels'] == 0
    for extra, rows in [(('--sheet', tmp_path/'sheet.png'), [sample]),
                        ((), [sample | {'before': 'before.png'}])]:
        missing = run(tmp_path, rows, *extra, no_pillow=True)
        assert missing.returncode == 2 and 'need Pillow' in missing.stderr


def test_optional_png_matches_ppm_and_can_write_contact_sheet(tmp_path):
    Image = pytest.importorskip('PIL.Image')
    rgb = bytes([0, 0, 0, 4, 5, 6])
    write_ppm(tmp_path/'before.ppm', 2, 1, rgb)
    Image.frombytes('RGB', (2, 1), rgb).save(tmp_path/'after.png')
    target = tmp_path/'sheet.png'
    result = run(tmp_path, [paired(after='after.png', viewport=[0, 0, 2, 1])], '--sheet', target)
    assert result.returncode == 0, result.stderr
    assert json.loads(result.stdout)['rgb_change']['inside']['changed_pixels'] == 0
    with Image.open(target) as sheet:
        assert sheet.size == (720, 232)
    original = target.read_bytes()
    assert run(tmp_path, [paired(viewport=[0, 0, 2, 1], after='after.png')], '--sheet', target).returncode == 2
    assert target.read_bytes() == original
    Image.new('RGBA', (2, 1), (255, 0, 127, 0)).save(tmp_path/'after.png')
    translucent = run(tmp_path, [paired(after='after.png', viewport=[0, 0, 2, 1])])
    assert translucent.returncode == 2 and 'flatten it explicitly' in translucent.stderr
