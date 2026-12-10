"""Retail source writers are the oracle for native font geometry and state."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from native_compilation_fixture import planned_sources
from aot_stage import source_block_with_newline as body


def test_native_font_source(tmp_path):
    elf=os.environ.get('AT1_ELF')
    generated=os.environ.get('AT1_GENERATED') or os.environ.get('AT1_WIDE_GENERATED')
    if not elf or not generated:
        pytest.skip('requires retail ELF and original generated AOT')
    raw=Path(generated)
    image=Path(elf).read_bytes()
    units={name:(raw/name).read_text() for name in ('unit_0003.cpp','unit_0006.cpp','unit_000C.cpp','unit_00B4.cpp','unit_00B5.cpp')}
    native=planned_sources(raw, Path(elf), ('screen',), output=tmp_path)
    parts=[]
    for name in units:
        targets={int(entry):int(address,16) for entry,address in
            re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',units[name])}
        units[name]=(units[name],targets)
    def function(name,source,lo,hi):
        block=body(source,lo,hi)
        def call(match):
            unit,entry=match.groups()
            return f'test_callee(c,0x{units["unit_"+unit+".cpp"][1][int(entry)]:x}u)'
        # A controlled call boundary is shared by the retail oracle and the
        # transformed writer. Float conversion itself remains retail AOT.
        block=re.sub(r'unit_([0-9A-F]{4})\(c, (\d+)u, depth \+ 1u\)',call,block)
        return (f'void {name}(ps2::Cpu &c) {{ using namespace ps2; unsigned depth=0;\n'
                f'    goto L_{lo:08X};\n'+block+f'\nL_{hi:08X}: return;\n}}\n')
    # The only callee not otherwise present in the owned units is display flush.
    src=(raw/'unit_0001.cpp').read_text()
    units['unit_0001.cpp']=(src,{int(entry):int(address,16) for entry,address in
        re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',src)})
    for unit,lo,hi,label in (
        ('0003',0x10f6a4,0x10f7e0,'bar'),
        ('0006',0x11a000,0x11a1cc,'numbers'),
        ('000C',0x131c2c,0x131f14,'glyphs'),
        ('000C',0x13288c,0x1329f4,'rectangle'),
    ):
        key=f'unit_{unit}.cpp'
        parts.append(function('oracle_'+label,units[key][0],lo,hi))
        parts.append(function('native_'+label,native[key],lo,hi))
    for unit,lo,hi,label in (
        ('00B4',0x3d25e8,0x3d2680,'unsigned_float'),
        ('00B5',0x3d4950,0x3d49a8,'classify_float'),
    ):
        parts.append(function('oracle_'+label,units[f'unit_{unit}.cpp'][0],lo,hi))
    (tmp_path/'font_aot.inc').write_text('\n'.join(parts))
    binary=tmp_path/'native-font-source'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-w',
             '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
             '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
             '-I'+str(ROOT/'upstream/runtime/engine/include'),
             '-I'+str(tmp_path),str(ROOT/'native/at1_widescreen.cpp'),
             str(Path(__file__).with_name('native_font_source_cpu.cpp')),'-o',str(binary)]
    result=subprocess.run(command,capture_output=True,text=True,timeout=180)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary),elf],capture_output=True,text=True,timeout=90)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS source font' in result.stdout
