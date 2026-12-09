"""Pinned glyph uploads and both retail consumers through native resource IDs."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest
from native_compilation_fixture import assert_raw_mutations_rejected

from retail_render_probe import texture_pc_function

ROOT=Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def glyph_cache(tmp_path_factory):
    raw=Path(os.environ.get('AT1_GENERATED',''))
    elf=Path(os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf')))
    if not (raw/'unit_000C.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_glyph_cache_units as glyph
    units={u:(raw/f'unit_{u}.cpp').read_text() for u in ('000B','000C','008F')}
    data=elf.read_bytes()
    native={u:glyph.instrument_unit(f'unit_{u}.cpp',units[u],data) for u in ('000B','000C')}
    mutations = []
    for u,lo,hi in (('000C',0x131708,0x131a8c),('000C',0x131c2c,0x131f14),
                    ('000B',0x12cd90,0x12d158)):
        block=glyph.body(units[u],lo,hi)
        changed=units[u].replace(block,block.replace('c.budget -=','c.budget +=',1),1)
        assert changed != units[u]
        mutations.append((f'unit_{u}.cpp', changed.encode()))
    out=tmp_path_factory.mktemp('native-glyph-cache')
    assert_raw_mutations_rejected(out, mutations, raw=raw, elf=elf)

    def wrap(name, text, lo, hi):
        return '\n'.join(texture_pc_function(name, glyph.body(text, lo, hi), 'std::abort();')) + '\n'

    oracle=''
    for name,u,lo,hi in (
        ('uploads','000C',0x131708,0x131a8c),('text','000C',0x131c2c,0x131f14),
        ('record','000B',0x12cd90,0x12d158),('record_draw','000B',0x12de10,0x12de80),
        ('text_draw','000C',0x13233c,0x132510)):
        oracle+=wrap('retail_'+name,units[u],lo,hi)+wrap('native_'+name,native[u],lo,hi)
    oracle+=wrap('retail_setup',units['008F'],0x33e018,0x33e200)
    (out/'glyph_oracle.inc').write_text(oracle)
    cop=(ROOT/'upstream/runtime/runtime/src/cop.cpp').read_text()
    (out/'glyph_cop.inc').write_text('namespace ps2 { unsigned g_vi24{};\n'+
        cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')]+'\n}\n')
    binary=out/'glyph-cache'
    result=subprocess.run([*shlex.split(os.environ.get('CXX','clang++')),
        '-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),'-I'+str(out),
        str(Path(__file__).with_name('native_glyph_cache_cpu.cpp')),'-o',str(binary)],
        capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['constructors','updates','yield','guards','lifetime'])
def test_native_glyph_source(glyph_cache,case):
    binary,elf=glyph_cache
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=45,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
