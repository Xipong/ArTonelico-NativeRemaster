"""The actual source fade math publishes identical colors/corners without packets."""
import os
from pathlib import Path
import re

from rendering.effects.effect_cpu_fixture import run_screen_source, screen_source
from retail_render_probe import load_stage


def test_source_fades_match_retail_values(tmp_path):
    raw, source = screen_source('000C')
    block = load_stage('aot_stage').source_block
    from native_compilation_fixture import planned_sources
    native=planned_sources(raw, Path(os.environ['AT1_ELF']), ('resource',))['unit_000C.cpp']
    def body(text):
        text=block(text,0x130fd4,0x1311e0)
        text=re.sub(r'unit_0003\(c,\s*249u,\s*depth\s*\+\s*1u\)', 'material(c)',text)
        text=re.sub(r'unit_0001\(c,\s*259u,\s*depth\s*\+\s*1u\)', 'flush(c)',text)
        return re.sub(r'unit_00B4\(c,\s*132u,\s*depth\s*\+\s*1u\)', 'integer(c)',text)
    code=(Path(__file__).with_name('screen_fade_source_cpu.cpp')).read_text()
    code=code.replace('/* SOURCE_ORACLE */','void retail(Cpu &c,unsigned depth=0){'+body(source)+'}\n')
    code=code.replace('/* NATIVE_SOURCE */','void native(Cpu &c,unsigned depth=0){'+body(native)+'}\n')
    run_screen_source(tmp_path, 'fade', code)
