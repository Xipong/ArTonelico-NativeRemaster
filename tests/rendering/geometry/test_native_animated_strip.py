"""Execute the complete animation/projector and its sorted strip leaf."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def strips(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    folder=tmp_path_factory.mktemp('animated-strip')
    sys.path.insert(0,str(ROOT/'tools'))
    from instrument_texture_residency_units import instrument_unit as residency
    spec=importlib.util.spec_from_file_location('animated',ROOT/'tools/instrument_animated_strip_units.py')
    stage=importlib.util.module_from_spec(spec);spec.loader.exec_module(stage)
    sources={name:(Path(raw)/f'unit_{name:04X}.cpp').read_text() for name in (0x1a,0xb,0x90)}
    changed=stage.instrument_unit('unit_001A.cpp',sources[0x1a],Path(elf).read_bytes())
    changed=residency('unit_001A.cpp',changed,Path(elf).read_bytes())
    functions={kind:''.join(stage.block(text,a,b) for a,b,*_ in stage.SPANS)
               for kind,text in (('raw',sources[0x1a]),('native',changed))}
    first=sources[0xb].index('L_0012CB38:\n');last=sources[0xb].index('c.pc = t; return; }',first)+len('c.pc = t; return; }')
    functions['helpers']=sources[0xb][first:last]+'\n'+stage.block(sources[0xb],0x12dfec,0x12e1f8)+stage.block(sources[0xb],0x12ec9c,0x12ed1c)
    functions['rotations']=stage.block(sources[0x90],0x341f90,0x342200)
    lines=[]
    for kind,body in functions.items():
        body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2,depth+1)',body)
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        lines += [f'void {kind}(Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',
            'switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
            'default:throw std::runtime_error("unexpected animated source entry");}',body,'}']
    (folder/'animated_strip_oracle.inc').write_text('\n'.join(lines)+'\n')
    cop=(ROOT/'upstream/runtime/runtime/src/cop.cpp').read_text()
    (folder/'animated_strip_cop.inc').write_text('namespace ps2 { unsigned g_vi24{};\n'+
        cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')]+'\n}\n')
    binary=folder/'animated-strip'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
        '-Wno-unused-label','-Wno-attributes','-I'+str(folder),'-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(Path(__file__).with_name('native_animated_strip_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    result=subprocess.run(command,capture_output=True,text=True,timeout=180)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['geometry','retained','resources','suspend','guards'])
def test_native_animated_strip(strips,case):
    binary,elf=strips
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=60)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
