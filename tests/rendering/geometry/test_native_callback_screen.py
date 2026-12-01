"""Exercise display/menu callback leaves from their authenticated raw AOT."""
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
def callbacks(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    folder=tmp_path_factory.mktemp('callback-screen')
    sys.path.insert(0,str(ROOT/'tools'))
    from instrument_texture_residency_units import instrument_unit as residency
    spec=importlib.util.spec_from_file_location('callback_stage',ROOT/'tools/instrument_screen_callback_units.py')
    stage=importlib.util.module_from_spec(spec);spec.loader.exec_module(stage)
    source=(Path(raw)/'unit_0004.cpp').read_text()
    native=stage.instrument_unit('unit_0004.cpp',source,Path(elf).read_bytes())
    native=residency('unit_0004.cpp',native,Path(elf).read_bytes())
    lines=[]
    for kind,text in (('raw',source),('native',native)):
        body=''.join(stage.part(text,a,b) for a,b,*_ in stage.SPANS)
        body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2,depth+1)',body)
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        lines += [f'void {kind if kind!="native" else "native_aot"}(Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',
                  'switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected callback screen entry");}',body,'}']
    (folder/'callback_screen_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary=folder/'callback-screen'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
             '-Wno-unused-label','-Wno-attributes','-I'+str(folder),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_callback_screen_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    result=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_callback_screen(callbacks,case):
    binary,elf=callbacks
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=30)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
