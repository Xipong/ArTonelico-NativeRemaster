"""The actual source fade math publishes identical colors/corners without packets."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import pytest

ROOT=Path(__file__).resolve().parents[3]

def test_source_fades_match_retail_values(tmp_path):
    raw=Path(os.environ.get('AT1_GENERATED',''))
    if not (raw/'unit_000C.cpp').is_file():
        pytest.skip('requires raw retail AOT in AT1_GENERATED')
    sys.path.insert(0,str(ROOT/'tools'))
    from native_compilation_fixture import planned_sources
    from aot_stage import source_block as block
    source=(raw/'unit_000C.cpp').read_text()
    native=planned_sources(raw, Path(os.environ['AT1_ELF']), ('resource',))['unit_000C.cpp']
    def body(text):
        text=block(text,0x130fd4,0x1311e0)
        text=re.sub(r'unit_0003\(c,\s*249u,\s*depth\s*\+\s*1u\)', 'material(c)',text)
        text=re.sub(r'unit_0001\(c,\s*259u,\s*depth\s*\+\s*1u\)', 'flush(c)',text)
        return re.sub(r'unit_00B4\(c,\s*132u,\s*depth\s*\+\s*1u\)', 'integer(c)',text)
    code=(Path(__file__).with_name('screen_fade_source_cpu.cpp')).read_text()
    code=code.replace('/* SOURCE_ORACLE */','void retail(Cpu &c,unsigned depth=0){'+body(source)+'}\n')
    code=code.replace('/* NATIVE_SOURCE */','void native(Cpu &c,unsigned depth=0){'+body(native)+'}\n')
    unit=tmp_path/'fade.cpp';unit.write_text(code);binary=tmp_path/'fade'
    rt=ROOT/'upstream/runtime/runtime'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20', '-iquote', ROOT / 'tests/rendering/effects','-mavx2','-O1','-g',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(rt/'include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),
        str(unit),'-o',str(binary)],check=True,timeout=90)
    subprocess.run([str(binary)],check=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
