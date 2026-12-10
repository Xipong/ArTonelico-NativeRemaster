"""Execute live HiP source initialization and reject every retired SDK entry."""
import importlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest
from native_compilation_fixture import compilation

ROOT=Path(__file__).resolve().parents[3]


def extract(raw,elf,out):
    sys.path.insert(0,str(ROOT/'tools'))
    sdk=importlib.import_module('instrument_graphics_sdk_units')
    boot=importlib.import_module('instrument_graphics_boot_units')
    effects=importlib.import_module('instrument_authored_effect_units')
    residency=importlib.import_module('instrument_texture_residency_units')
    data=elf.read_bytes()
    product=compilation('resource',raw=raw,elf=elf)
    sources={name:product.original[name].decode() for name in sdk.SPANS}
    predecessors=dict(sources)
    predecessors['unit_008C.cpp']=boot.instrument_unit('unit_008C.cpp',sources['unit_008C.cpp'],data)
    common=product.files['unit_008D.cpp'].decode()
    common=effects.graph_unit('unit_008D.cpp',common)
    predecessors['unit_008D.cpp']=boot.instrument_unit('unit_008D.cpp',common,data)
    changed={name:sdk.instrument_unit(name,value,data) for name,value in predecessors.items()}
    parts={
        'original_init':sdk.block(sources['unit_0013.cpp'],0x14ef5c,0x14efe4),
        'native_init':sdk.block(changed['unit_0013.cpp'],0x14ef5c,0x14efe4),
        'original_common':sdk.block(sources['unit_008D.cpp'],0x335fb8,0x3360d0),
        'native_common':sdk.block(changed['unit_008D.cpp'],0x335fb8,0x3360d0),
        'original_wait':sdk.block(sources['unit_008F.cpp'],0x33dd00,0x33e018),
        'original_movie':sdk.block(predecessors['unit_0013.cpp'],0x14ce04,0x14cf30),
        'native_movie':sdk.block(changed['unit_0013.cpp'],0x14ce04,0x14cf30),
        'original_menu_exit':sdk.block(sources['unit_0083.cpp'],0x30c34c,0x30c378),
        'native_menu_exit':sdk.block(changed['unit_0083.cpp'],0x30c34c,0x30c378),
    }
    retired={}
    for name,spans in sdk.SPANS.items():
        body=''.join(sdk.block(changed[name],lo,hi) for lo,hi,kind,_ in spans if kind=='retired')
        if body:
            key='retired_'+name[5:9]
            parts[key]=body;retired[key]=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
    eviction=residency.instrument_unit('unit_0003.cpp',(raw/'unit_0003.cpp').read_text(),data)
    body=sdk.block(eviction,residency.FIRST,residency.LAST)
    parts['retired_texture_eviction']=body
    retired['retired_texture_eviction']=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
    calls=sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,',''.join(parts.values()))))
    lines=['namespace proof {']+[f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in calls]+['}',
           'namespace extracted {using namespace ps2;using namespace proof;']
    for name,body in parts.items():
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        lines += [f'void {name}(Cpu &c,unsigned pc){{[[maybe_unused]]constexpr unsigned depth=0;',
                  'switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected SDK source entry");}',body,'}']
    lines += ['struct Retired {void (*run)(Cpu&,unsigned);unsigned pc;};','constexpr Retired retired[]{']
    for name,labels in retired.items():lines.extend(f'{{{name},0x{pc}u}},' for pc in labels)
    lines += ['};','}']
    out.write_text('\n'.join(lines)+'\n')
    # These are focused source excerpts. The screen stage separately verifies
    # every generated unit after all its source owners have composed.


def test_native_sdk_source_lifecycle(tmp_path):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires pinned retail AT1_ELF and raw AT1_GENERATED')
    extract(Path(raw),Path(elf),tmp_path/'native_sdk_oracle.inc')
    binary=tmp_path/'native-sdk'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
             '-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter','-Wno-attributes',
             '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
             '-I'+str(tmp_path),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_sdk_retirement_cpu.cpp')),'-o',str(binary)]
    build=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([binary,elf],capture_output=True,text=True,timeout=30,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode==0 and 'PASS native SDK source lifecycle' in run.stdout,run.stdout+run.stderr
    print(run.stdout,end='')
