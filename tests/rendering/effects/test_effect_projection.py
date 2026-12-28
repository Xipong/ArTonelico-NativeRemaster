"""Native VFX placement and bounded readback of two consecutive-frame witnesses."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
from zipfile import ZipFile

import pytest

ROOT = Path(__file__).resolve().parents[3]
ENGINE = ROOT / 'upstream/runtime/engine'


def run_projection(tmp_path, *extra):
    out = tmp_path / 'effect-projection'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I', ENGINE / 'include',
        '-I', ENGINE.parent / 'core/engine/include', '-I', ENGINE.parent / 'core/runtime/include', *extra,
        ROOT / 'tests/rendering/effects/effect_projection_cpu.cpp', ENGINE / 'effect_projection.cpp', '-o', out,
    ], check=True, timeout=45)
    subprocess.run([out], check=True, timeout=10)


def test_effect_projection_cpu(tmp_path):
    run_projection(tmp_path)


def test_effect_projection_source_oracle(tmp_path):
    directory = os.environ.get('AT1_GENERATED')
    if not directory:
        pytest.skip('set AT1_GENERATED to the pinned original or privately instrumented AOT units')
        return
    unit = (Path(directory) / 'unit_0016.cpp').read_bytes()
    first = unit.index(b'\nL_0015873C:\n') + 1
    next_label = unit.index(b'\nL_0015884C:\n') + 1
    body = unit[first:next_label]
    assert sha256(body).hexdigest() == 'fdffa059d482ddb727cbc2de1cd6dd79fcbf21fe9c34ad5f29fb27490f34a0eb'
    (tmp_path / 'effect_projection_oracle.inc').write_bytes(body)
    run_projection(tmp_path, '-DAT1_EFFECT_PROJECTION_ORACLE', '-I', tmp_path,
                   '-I', ENGINE.parent / 'runtime/include', '-Wno-unused-label')


@pytest.mark.parametrize('env, mode, axis, flags, ra, depth, first, last, count, culled, blends', [
    ('AT1_MODE17_PROJECTION_CAPTURE', 17, 1, 0x21, '0017c274', '000009e4', 34836, 34843, 340, 0, {'1', '3'}),
    ('AT1_MODE5_PROJECTION_CAPTURE', 5, 0, 0x20, '0017be5c', '00000a05', 27331, 27343, 740, 210, {'3'}),
])
def test_retained_projection_boundary(env, mode, axis, flags, ra, depth, first, last, count, culled, blends):
    """Authentic observed outputs, not enough to invent the source matrix."""
    path = os.environ.get(env)
    if not path:
        pytest.skip(f'set {env} to the named original private public-probe.zip')
        return
    with ZipFile(path) as archive:
        assert archive.getinfo('native.log').file_size <= 512 * 1024
        rows = [dict(field.split('=', 1) for field in line.split()[1:])
                for line in archive.read('native.log').decode().splitlines()
                if line.startswith('[at1-effect-source] kind=')]
    waves = {(r['ee'], r['wave']): r for r in rows if r['kind'] == 'wave'}
    vertices = [r for r in rows if r['kind'] == 'vertices']
    assert {int(r['ee']) for r in vertices} == set(range(first, last + 1))
    assert {r['mode'] for r in rows if r['kind'] == 'dispatch'} == {str(mode)}
    assert {int(r['axis']) for r in waves.values()} == {axis}
    assert {int(r['flags'], 16) for r in waves.values()} == {flags}
    assert {r['blend'] for r in waves.values()} == blends
    assert {(r['ee'], r['wave']) for r in vertices} == waves.keys()
    assert {(r['ra'], r['projected'], r['z']) for r in vertices} == {(ra, '1', f'{depth},{depth}')}
    # Neither archived trace carries the author diagonal or live vf20..vf23.
    assert all('local_xyz' not in r and 'matrix' not in r for r in vertices)
    assert len(vertices) == count
    assert sum(int(r['culled']) for r in vertices) == culled
    assert culled == sum(
        max(x0, x1) < 1728 * 16 or min(x0, x1) >= (1728 + 640) * 16 or
        max(y0, y1) < 1824 * 16 or min(y0, y1) >= (1824 + 448) * 16
        for x0, y0, x1, y1 in (map(int, r['xy'].split(',')) for r in vertices)
    )
