"""Exercise the rasterizer's sprite admission, independently of guest geometry hooks."""
import json
import os
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'


@pytest.fixture(scope='module')
def classify(tmp_path_factory):
    compiler = shutil.which('clang++')
    if not compiler:
        pytest.skip('renderer needs clang++')
    work = tmp_path_factory.mktemp('atlas')
    source, binary = work / 'grid.cpp', work / 'grid'
    source.write_text('''#include "setup.hpp"
#include <iostream>
int main() {
    using namespace ps2::gs;
    Context c{}; Vertex a{}, b{}; unsigned wide, scale; std::uint64_t attr;
    while (std::cin >> wide >> scale >> attr >> c.tex0 >> c.tex1 >> c.clamp
        >> a.x >> a.y >> b.x >> b.y >> a.u >> a.v >> b.u >> b.v)
        std::cout << gpu::prim_setup::wide_point_grid(wide, scale, c, attr, a, b) << '\\n';
}
''')
    subprocess.run([compiler, '-std=c++20', '-I'+str(RUNTIME/'include'),
                    '-I'+str(RUNTIME/'src/gs/gpu'), source, '-o', binary], check=True)

    def call(rows):
        data = ''.join(' '.join(str(x) for x in r)+'\n' for r in rows)
        return list(map(int, subprocess.check_output([binary], text=True, input=data).split()))
    return call


def test_raster_class_and_refusals(classify):
    # Values from a right-anchored HP digit, including the original half-texel phase.
    digit = [1, 4, 342, 2307396644405059584, 0, 0, 36772, 37136, 36880, 37344, 3656, 936, 3800, 1144]
    refusals = [(0, 0), (1, 1), (2, 70), (3, digit[3] ^ (1 << 20)), (4, 32), (5, 1),
                (8, digit[6]+144), (8, digit[6]-108), (9, digit[9]+16), (10, digit[10]+1)]
    rows = [digit]
    for key, value in refusals:
        row = digit.copy()
        row[key] = value
        rows.append(row)
    assert classify(rows) == [1] + [0]*len(refusals)


def test_matched_battle_scope(classify):
    path = os.getenv('AT1_BATTLE_TRACE')
    if not path:
        pytest.skip('needs original frame-27998 GS trace')
    with open(path) as f:
        primitives = [json.loads(line.removeprefix('[gs-raw] ')) for line in f if line.startswith('[gs-raw] ')]
    assert [p['primitive'] for p in primitives] == list(range(635))
    assert {p['render_frame'] for p in primitives} == {27998}
    rows, ids = [], []
    for p in primitives:
        if len(p['vertices']) != 2:
            continue
        i = p['primitive']
        a, b = p['vertices']
        x, y = a['xyz'][:2]
        end, bottom = b['xyz'][:2]
        if 531 <= i <= 610:  # party owner: apply the separately tested right-anchor transform
            right = (p['xyoffset'] & 0xffff) + 640*16
            x, end = ((3*edge+right)//4 for edge in (x, end))
        rows.append([1, 4, p['attr'], p['tex0'], p['tex1'], p['clamp'], x, y, end, bottom, *a['uv'], *b['uv']])
        ids.append(i)
    hits = [i for i, v in zip(ids, classify(rows), strict=True) if v]
    assert hits == [*range(536, 550), *range(557, 571), *range(578, 594), *range(596, 607)]
