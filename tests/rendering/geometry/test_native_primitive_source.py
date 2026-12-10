"""Execute retail and native primitive authors against the same source values."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_screen_primitive_units as instrument
from aot_stage import source_block_with_newline as body


def test_native_primitive_source(tmp_path):
    elf=os.environ.get('AT1_ELF')
    generated=os.environ.get('AT1_GENERATED') or os.environ.get('AT1_WIDE_GENERATED')
    if not elf or not generated:pytest.skip('requires retail ELF and original generated AOT')
    raw=Path(generated);image=Path(elf).read_bytes()
    sources={name:(raw/name).read_text() for name in (*instrument.UNITS,'unit_0001.cpp')}
    native={name:instrument.instrument_unit(name,source,image) for name,source in sources.items()}
    targets={name:{int(entry):int(address,16) for entry,address in
        re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',source)} for name,source in sources.items()}
    parts=[]
    def function(label,block,entry,exit=None):
        def call(match):
            unit,number=match.groups()
            return f'test_callee(c,0x{targets["unit_"+unit+".cpp"][int(number)]:x}u)'
        block=re.sub(r'unit_([0-9A-F]{4})\(c, (\d+)u, depth \+ 1u\)',call,block)
        block=block.replace('[[clang::musttail]] return unit_000A(c, 1u, depth);','goto L_00128000;')
        block=block.replace('[[clang::musttail]] return unit_000A(c, 26u, depth);','goto L_00128728;')
        return (f'void {label}(ps2::Cpu &c) {{ using namespace ps2; unsigned depth=0;\n'
                f'    goto L_{entry:08X};\n'+block+(f'\nL_{exit:08X}: return;\n' if exit else '')+'}\n')
    for unit,lo,hi,label in (
        ('0003',0x10f0e8,0x10f374,'border'),('0003',0x10f4f8,0x10f6a4,'strip'),
        ('0004',0x1120b8,0x1122a8,'stq'),('000B',0x12cd90,0x12d158,'fog'),
    ):
        name=f'unit_{unit}.cpp'
        for kind,source in (('oracle',sources[name]),('native',native[name])):
            parts.append(function(kind+'_'+label,body(source,lo,hi),lo,hi))
    for kind,tree in (('oracle',sources),('native',native)):
        nine,ten=tree['unit_0009.cpp'],tree['unit_000A.cpp']
        rectangle=instrument.interval(nine,0x127ee0,0x128000)+body(ten,0x128000,0x128080)
        # The shared loop boundary is the output's terminal observation, not
        # part of a second invocation. Retain the depth-override return too.
        rectangle+='\nL_00128724:\n    set32(c.r[14],ld32(c.r[29].w[0]+208));\n'
        parts.append(function(kind+'_hse_rectangle',rectangle,0x127ee0,0x128728))
        strip=body(ten,0x1281e4,0x12832c)+body(ten,0x1286a0,0x128728)
        parts.append(function(kind+'_hse_strip',strip,0x1281e4,0x128728))
        parts.append(function(kind+'_hse_rotated',body(ten,0x128598,0x128728),0x128598,0x128728))
    (tmp_path/'primitive_aot.inc').write_text('\n'.join(parts))
    binary=tmp_path/'native-primitive-source'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-w',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(tmp_path),
        str(Path(__file__).with_name('native_primitive_source_cpu.cpp')),'-o',str(binary)]
    result=subprocess.run(command,capture_output=True,text=True,timeout=180)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary),elf],capture_output=True,text=True,timeout=90)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS source primitives' in result.stdout
