"""Actual HSE source arithmetic feeds completed native shapes without SPR output."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import pytest
ROOT=Path(__file__).resolve().parents[3]


def test_hse_source_matches_retail_simple_and_rotated_shapes(tmp_path):
    raw=Path(os.environ.get('AT1_GENERATED',''))
    if not (raw/'unit_0009.cpp').is_file():pytest.skip('requires raw retail AOT in AT1_GENERATED')
    sys.path.insert(0,str(ROOT/'tools'))
    from aot_stage import source_block_with_newline as body
    from instrument_hse_screen_writers import transform
    original=(raw/'unit_0009.cpp').read_text();native=transform(original)
    code=(Path(__file__).with_name('hse_screen_source_cpu.cpp')).read_text()
    generated=''
    for tag,text in (('retail',original),('native',native)):
        for rotated,lo,hi in ((False,0x126790,0x1269f8),(True,0x126abc,0x126ea0)):
            part=body(text,lo,hi)
            part=part.replace('goto L_00126EA0;','goto complete;')
            part=re.sub(r'unit_00B2\(c, (287|278)u, depth \+ 1u\)',lambda m:f'trig(c,{m[1]}u)',part)
            generated+=f'void {tag}_{int(rotated)}(Cpu &c,unsigned depth=0){{\n'+part+'\ncomplete:\n'
            if tag=='native':generated+='hse_screen::finish(c);\n'
            generated+='return;\n}\n'
    code=code.replace('/* SOURCE_FUNCTIONS */',generated)
    unit=tmp_path/'hse.cpp';unit.write_text(code);binary=tmp_path/'hse'
    rt=ROOT/'upstream/runtime/runtime'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20', '-iquote', ROOT / 'tests/rendering/effects','-mavx2','-O1','-g',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(rt/'include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),
        str(unit),'-o',str(binary)],check=True,timeout=90)
    subprocess.run([str(binary)],check=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
