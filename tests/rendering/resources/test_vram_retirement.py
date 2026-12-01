"""Exercise the actual callers after deleting the complete physical pool."""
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
def retirement(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires authenticated retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    spec=importlib.util.spec_from_file_location('vram_stage',ROOT/'tools/instrument_vram_retirement_units.py')
    stage=importlib.util.module_from_spec(spec);spec.loader.exec_module(stage)
    folder=tmp_path_factory.mktemp('vram-retirement')
    code=[];callers=[];retired=[]
    for name in sorted(set(stage.SPANS)|set(stage.CALLERS)):
        source=(Path(raw)/name).read_text()
        current=stage.instrument_unit(name,source,Path(elf).read_bytes())
        for first,last,*_ in stage.SPANS.get(name,()):
            body=stage.part(current,first,last)
            labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
            method=f'retired_{first:x}'
            code += [f'void {method}(Cpu &c,unsigned pc){{(void)c;switch(pc){{'+''.join(
                f'case 0x{pc}:goto L_{pc};' for pc in labels)+'default:throw std::runtime_error("unexpected retired entry");}',body,'}']
            retired += [(method,int(pc,16)) for pc in labels]
        for first,last,*_ in stage.CALLERS.get(name,()):
            callers.append((first,last))
            for kind,text in [('raw',source),('native',current)]:
                body=stage.part(text,first,last)
                body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2)',body)
                code += [f'void {kind}_{first:x}(Cpu &c){{constexpr unsigned depth=0;(void)depth;',body,
                         f'c.pc=0x{last:x};return;','}']
    code += ['struct Caller {unsigned first,last;void(*raw)(Cpu&);void(*native)(Cpu&);};',
             'constexpr Caller callers[]={'+','.join(f'{{0x{a:x},0x{b:x},raw_{a:x},native_{a:x}}}' for a,b in callers)+'};',
             'struct Retired {unsigned pc;void(*run)(Cpu&,unsigned);};',
             'constexpr Retired retired[]={'+','.join(f'{{0x{pc:x},{fn}}}' for fn,pc in retired)+'};']
    (folder/'vram_retirement_oracle.inc').write_text('\n'.join(code)+'\n')
    binary=folder/'vram-retirement'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
             '-Wno-unused-label','-Wno-attributes','-I'+str(folder),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('vram_retirement_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    result=subprocess.run(command,capture_output=True,text=True,timeout=90)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['callers','retired','guards'])
def test_vram_retirement(retirement,case):
    binary,elf=retirement
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=30)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
