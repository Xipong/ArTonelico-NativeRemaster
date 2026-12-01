"""Run actual eager/deferred TIM constructors and compare their owned images."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess

import pytest

ROOT=Path(__file__).resolve().parents[3]


def stage():
    spec=importlib.util.spec_from_file_location('construction',ROOT/'tools/instrument_texture_construction_units.py')
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module


def extract(raw,elf,out):
    module=stage();data=elf.read_bytes()
    sources={name:(raw/name).read_text() for name in (*module.SPANS,'unit_008F.cpp')}
    native={name:module.instrument_unit(name,text,data) for name,text in sources.items()}
    bodies={}
    for kind,files in (('raw',sources),('native',native)):
        bodies[kind]=''.join(module.block(files['unit_0002.cpp'],a,b) for a,b,*_ in module.SPANS['unit_0002.cpp'])
    for name,lo,hi in (('reorder',0x109798,0x1098a4),('convert16',0x10998c,0x109a8c),
                       ('dimensions',0x109f70,0x10a064),('repack32',0x1098a4,0x10998c),
                       ('expand16',0x10ab24,0x10abd8),('luminance',0x10ad84,0x10ae48),
                       ('palette_copy',0x10b178,0x10b1e8)):
        bodies[name]=module.block(sources['unit_0002.cpp'],lo,hi)
    bodies['setup']=module.block(sources['unit_008F.cpp'],0x33e018,0x33e200)
    bodies['retired']=module.block(native['unit_0003.cpp'],0x10ca18,0x10caa8)
    lines=[]
    for name,body in bodies.items():
        body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2,depth+1)',body)
        body=re.sub(r'if \(t - 0x0033C000u.*?return dispatch\(c, 0u, depth\);','pc=t;goto dispatch_pc;',body)
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        lines += [f'void {name}([[maybe_unused]]Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{',
                  'dispatch_pc:switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected texture constructor entry");}',body,'}']
    lines += ['unsigned source_pc(unsigned entry){switch(entry){']
    lines += [f'case {entry}u:return 0x{pc}u;' for entry,pc in re.findall(
        r'case (\d+)u: goto L_([0-9A-F]{8});',sources['unit_0002.cpp'])]
    lines += ['default:throw std::runtime_error("unexpected source texture call");}}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def construction(tmp_path_factory):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    folder=tmp_path_factory.mktemp('texture-construction')
    extract(Path(raw),Path(elf),folder/'texture_construction_oracle.inc')
    binary=folder/'texture-construction'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
             '-Wno-unused-label','-Wno-attributes','-I'+str(folder),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_texture_construction_cpu.cpp')),'-o',str(binary)]
    if os.environ.get('AT1_UI_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
    result=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert result.returncode==0,result.stdout+result.stderr
    return binary,elf


@pytest.mark.parametrize('case',['images','palettes','conversion','suspend','readiness','guards'])
def test_native_texture_construction(construction,case):
    binary,elf=construction
    result=subprocess.run([binary,elf,case],capture_output=True,text=True,timeout=30)
    assert result.returncode==0 and f'PASS {case}' in result.stdout,result.stdout+result.stderr
