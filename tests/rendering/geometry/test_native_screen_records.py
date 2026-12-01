"""Run the remaining record writers through their actual retail AOT bodies."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]


def stage():
    spec=importlib.util.spec_from_file_location('records',ROOT/'tools/instrument_screen_record_units.py')
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module


def extract(raw,elf,out):
    sys.path.insert(0,str(ROOT/"tools"))
    from instrument_texture_residency_units import instrument_unit as residency
    module=stage();data=elf.read_bytes()
    sources={name:(raw/name).read_text() for name in module.SPANS}
    native={name:module.instrument_unit(name,text,data) for name,text in sources.items()}
    native={name:residency(name,text,data) for name,text in native.items()}
    lines=[]
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in module.SPANS.items():
            body=''.join(module.block(files[name],a,b) for a,b,*_ in spans)
            body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2,depth+1)',body)
            labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
            lines += [f'void {kind+name[5:9]}(Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',
                      'switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
                      'default:throw std::runtime_error("unexpected screen record entry");}',body,'}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def records(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    folder=tmp_path_factory.mktemp('screen-records')
    extract(Path(raw),Path(elf),folder/'screen_records_oracle.inc')
    binary=folder/'screen-records'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
             '-Wno-unused-label','-Wno-attributes','-I'+str(folder),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_screen_records_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    result=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_screen_records(records,case):
    binary,elf=records
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=30)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
