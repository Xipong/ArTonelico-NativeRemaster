"""Exercise the public drawable comparison CLIs with lossless probe archives."""
import io
import json
from pathlib import Path
import subprocess
import sys
from zipfile import ZipFile

from PIL import Image
import pytest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
MOVIE = 'AT_OP01.SFD;1 -> found\n'
WHOLE_MOVIE = MOVIE + ''.join(
    f'[native-fmv] record=35 picture={i} qwc=72320 result=one-whole-draw\n' for i in range(4))
TITLE = ('[native-title] admitted_one=0 admitted_two=30 admitted_direct=0 layers=2 '
         'content_hits=29 content_misses=1\n'
         '[native-title-io] material=1 host_uploads=1 resident_fills=1 resident_reads=29\n')


def capture(path, samples, log, *, title=False, tiny=False):
    size, viewport = ((1920, 1080), [240, 0, 1440, 1080]) if title else ((1365, 767), [171, 0, 1022, 767])
    records = []
    with ZipFile(path, 'x') as archive:
        for i, (frame, red) in enumerate(samples):
            member = f'present_{i:05}.png'
            buffer = io.BytesIO()
            Image.new('RGB', (2, 2) if tiny else size, (red, 0, 0)).save(buffer, 'PNG')
            archive.writestr(member, buffer.getvalue())
            records.append(dict(source_frame=frame, size=size, viewport=viewport, file=member))
        archive.writestr('public-probe.json', json.dumps(dict(launcher_sha256='a' * 64,
            private_launch={'child_exit_code': 0}, presented_frames=records)))
        archive.writestr('native.log', log)
    return path


def run_cli(name, old, new, output, *args):
    return subprocess.run([sys.executable, str(TOOLS / name), str(old), str(new), '--output', str(output), *args],
                          cwd=output.parent, text=True, capture_output=True)


@pytest.mark.parametrize('bad_input,diagnostic', [('duplicate', 'duplicate source frame'), ('tiny', 'image size')])
def test_opening_refuses_ambiguous_or_mislabeled_frames(tmp_path, bad_input, diagnostic):
    frames = [(1, 5), (2, 12), (3, 30)]
    old = capture(tmp_path / 'old.zip', frames, MOVIE)
    new = capture(tmp_path / 'new.zip', frames + (frames[:1] if bad_input == 'duplicate' else []),
                  WHOLE_MOVIE, tiny=bad_input == 'tiny')
    output = tmp_path / 'out.zip'
    run = run_cli('compare_opening_drawables.py', old, new, output)
    assert run.returncode != 0 and diagnostic in run.stderr
    assert not output.exists()


@pytest.mark.parametrize('difference', [False, True])
def test_opening_matches_refresh_and_preserves_lossless_difference(tmp_path, difference):
    old = capture(tmp_path / 'old.zip', [(1, 0), (3, 3), (4, 4), (5, 5)], MOVIE)
    new = capture(tmp_path / 'new.zip', [(5, 5), (2, 9), (4, 20 if difference else 4), (3, 3), (1, 0)], WHOLE_MOVIE)
    output = tmp_path / 'out.zip'
    run = run_cli('compare_opening_drawables.py', old, new, output)
    assert run.returncode == (2 if difference else 0), run.stderr
    with ZipFile(output) as archive:
        result = json.loads(archive.read('comparison.json'))
        assert result == json.loads(run.stdout)
        assert result['unpaired'] == [2] and result['black_frames'] == [1]
        assert [r['source_frame'] for r in result['frames']] == [3, 4, 5]
        assert result['distinct_original'] == 3 and result['exact'] == (2 if difference else 3)
        frame = result['frames'][1]
        assert frame['different_box'] == ([0, 0, 1365, 767] if difference else None)
        assert frame['max_channel_delta'] == (16 if difference else 0)
        with Image.open(io.BytesIO(archive.read('00004-middle-whole.png'))) as image:
            assert image.size == (530, 340) and image.getpixel((0, 0)) == (20 if difference else 4, 0, 0)


def test_title_retains_motion_timing_and_representative_crops(tmp_path):
    samples = [(n, n) for n in range(1, 31) if n != 2]
    old = capture(tmp_path / 'old.zip', samples, 'QA uses the original strip producer', title=True)
    new = capture(tmp_path / 'new.zip', [(n, r + (n == 30)) for n, r in samples], TITLE, title=True)
    output = tmp_path / 'out.zip'
    run = run_cli('compare_title_motion.py', old, new, output, '--first', '1', '--last', '30')
    assert run.returncode == 0, run.stderr
    with ZipFile(output) as archive:
        result = json.loads(archive.read('comparison.json'))
        assert json.loads(run.stdout) == {k: v for k, v in result.items() if k != 'frames'}
        assert result['missing'] == [2] and result['exact_frames'] == 28
        assert result['frames'][-1]['max_channel_delta'] == 1
        assert len(archive.namelist()) == 23
        for n in (1, 16, 30):
            with Image.open(io.BytesIO(archive.read(f'{n:05}-logo-current.png'))) as crop:
                assert crop.size == (790, 520) and crop.getpixel((0, 0)) == (n + (n == 30), 0, 0)
        with Image.open(io.BytesIO(archive.read('left-original-motion.png'))) as motion:
            assert motion.size == (530, 230) and motion.n_frames == 29
            assert motion.info['duration'] == 33
            motion.seek(28)
            assert motion.getpixel((0, 0)) == (30, 0, 0)
