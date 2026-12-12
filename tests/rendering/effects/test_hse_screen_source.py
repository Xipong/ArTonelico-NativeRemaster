"""Actual HSE source arithmetic feeds completed native shapes without SPR output."""
from pathlib import Path
import re

from rendering.effects.effect_cpu_fixture import run_screen_source, screen_source
from retail_render_probe import load_stage


def test_hse_source_matches_retail_simple_and_rotated_shapes(tmp_path):
    _, original = screen_source('0009')
    body = load_stage('aot_stage').source_block_with_newline
    native = load_stage('instrument_hse_screen_writers').transform(original)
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
    run_screen_source(tmp_path, 'hse', code)
