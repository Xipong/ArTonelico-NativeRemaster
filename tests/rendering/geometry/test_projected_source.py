"""Execute every remaining retail projected author before and after cutover."""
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
    spec=importlib.util.spec_from_file_location('projected',ROOT/'tools/instrument_projected_units.py')
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module


def extract(raw,elf,out):
    sys.path.insert(0,str(ROOT/"tools"))
    from instrument_texture_residency_units import instrument_unit as residency
    module=stage();data=elf.read_bytes()
    sources={name:(raw/name).read_text() for name in module.SPANS}
    native={name:module.instrument_unit(name,text,data) for name,text in sources.items()}
    native={name:residency(name,text,data) for name,text in native.items()}
    parts={}
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in module.SPANS.items():
            parts[kind+name[5:9]]=''.join(module.block(files[name],a,b) for a,b,*_ in spans)
    parts['projector']=module.block(sources['unit_0016.cpp'],0x15873c,0x15884c)
    lines=['namespace proof {']
    for name in ('unit_0001','unit_0003','unit_0015','unit_0016'):
        lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);']
    lines+=['}','namespace oracle {using namespace ps2;using namespace proof;']
    for name,body in parts.items():
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        dispatch='switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)
        dispatch+='default:throw std::runtime_error("unexpected projected source entry");}'
        lines += [f'void {name}(Cpu&c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',dispatch,body,'}']
    lines+=['}','namespace proof {']
    for name,text in sources.items():
        lines += [f'unsigned pc_{name[5:9]}(unsigned entry){{switch(entry){{']
        for entry,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',text):
            lines += [f'case {entry}u:return 0x{pc}u;']
        lines += ['default:throw std::runtime_error("unexpected source unit entry");}}']
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def projected(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    folder=tmp_path_factory.mktemp('projected-source')
    extract(Path(raw),Path(elf),folder/'projected_source_oracle.inc')
    binary=folder/'projected'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
             '-Wno-unused-label','-Wno-attributes','-I'+str(folder),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('projected_source_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    result=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['shapes','resources','suspend','stq','guards'])
def test_projected_source(projected,case):
    binary,elf=projected
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=30)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
