"""Retire closed SDK font/material components and preserve the profiling thread."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest
from native_compilation_fixture import assert_raw_mutations_rejected, compilation
from aot_stage import source_block as part

ROOT=Path(__file__).resolve().parents[3]


RETIRED = {
    'unit_0013.cpp': ((0x14d7f4, 0x14db60), (0x14e0ec, 0x14e794), (0x14edbc, 0x14ee60), (0x14ee84, 0x14eea0),),
    'unit_008F.cpp': ((0x33d6e0, 0x33d9d0), (0x33ebf0, 0x33ec78), (0x33efc0, 0x33f088), (0x33f170, 0x33f350),),
    'unit_0090.cpp': ((0x340360, 0x3405d0), (0x3409e8, 0x341c40), (0x342988, 0x342ce0),),
}


def test_native_font_sdk_retirement(tmp_path):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires pinned retail AT1_ELF and raw AT1_GENERATED')
    sys.path.insert(0,str(ROOT/'tools'))
    raw,elf=Path(raw),Path(elf)
    product=compilation(raw=raw, elf=elf)
    names=('unit_0013.cpp','unit_008F.cpp','unit_0090.cpp','unit_00A7.cpp')
    source={name:(raw/name).read_text() for name in names}
    changed={name:product.files[name].decode() for name in names}
    # A changed thread body cannot silently retain its former debug writes.
    altered=source['unit_00A7.cpp'].replace('c.r[18].d[0] | 224ull','c.r[18].d[0] | 240ull',1)
    assert altered != source['unit_00A7.cpp']
    mutations = [('unit_00A7.cpp', altered.encode())]
    material=part(source['unit_008F.cpp'],0x33d6e0,0x33d9d0)
    altered=material.replace('set32(c.r[3], 76u)','set32(c.r[3], 77u)',1)
    assert altered!=material
    mutations.append(('unit_008F.cpp', source['unit_008F.cpp'].replace(material,altered,1).encode()))
    assert_raw_mutations_rejected(tmp_path, mutations, raw=raw, elf=elf)
    pieces={}
    for name in names[:-1]:
        pieces['retired_'+name[5:9]]=''.join(part(changed[name],lo,hi)
                                           for lo,hi in RETIRED[name])
    for name,values in [('original_thread',source),('native_thread',changed)]:
        pieces[name]=part(values['unit_00A7.cpp'],0x39efe8,0x39f0d8)
    calls={(0xaf,115):0x3bd2b8,(0xa7,428):0x39f388,(0x90,267):0x342f20}
    lines=['namespace proof {void callee(ps2::Cpu&,unsigned,unsigned);}',
           'namespace extracted {using namespace ps2;using namespace proof;']
    retired=[]
    for name,body in pieces.items():
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        def callback(match):
            unit,entry,depth=match.groups()
            return f'callee(c,0x{calls[(int(unit,16),int(entry))]:x}u,{depth})'
        body=re.sub(r'unit_([0-9A-F]{4})\(c, (\d+)u, (depth(?: \+ 1u)?)\)',callback,body)
        lines += [f'void {name}(Cpu &c,unsigned pc,unsigned depth=0){{',
                  'switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected font/thread source entry");}',body,'}']
        if name.startswith('retired_'):retired.extend((name,pc) for pc in labels)
    lines += ['struct Retired {void (*run)(Cpu&,unsigned,unsigned);unsigned pc;};',
              'constexpr Retired retired[]{']
    lines.extend(f'{{{name},0x{pc}u}},' for name,pc in retired)
    lines += ['};','}']
    (tmp_path/'native_font_sdk_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary=tmp_path/'native-font-sdk'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
             '-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter','-Wno-attributes',
             '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
             '-I'+str(tmp_path),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_font_sdk_retirement_cpu.cpp')),'-o',str(binary)]
    build=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([binary],capture_output=True,text=True,timeout=45,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode==0 and 'PASS native font and material SDK retirement' in run.stdout,run.stdout+run.stderr
    print(run.stdout,end='')


@pytest.mark.parametrize('transfer',['call','scheduler'])
def test_retired_material_source_call_refused(transfer):
    raw=os.environ.get('AT1_GENERATED')
    if not raw:pytest.skip('requires pinned retail raw AT1_GENERATED')
    sys.path.insert(0,str(ROOT/'tools'))
    from instrument_screen_units import validate_retired_calls
    source=(Path(raw)/'unit_008F.cpp').read_text()
    # Use the actual AOT dispatch map. A new caller or continuation into any
    # removed component must fail composition before an executable is built.
    dispatch='\n'.join(re.findall(r'^\s*case \d+u: goto L_[0-9A-F]{8};',source,re.M))
    slots={int(pc,16):int(slot) for slot,pc in re.findall(
        r'case (\d+)u: goto L_([0-9A-F]{8});',dispatch)}
    for first,last in RETIRED['unit_008F.cpp']:
        work=f'unit_008F(c, {slots[first]}u, depth + 1u);' if transfer=='call' else f'c.pc = 0x{last-4:x}u | kUnwind; return;'
        with pytest.raises(ValueError,match='retired SDK material still has a source caller'):
            validate_retired_calls({'unit_008F.cpp':dispatch,'unit_0001.cpp':work})
    # These are genuine adjacent CPU callback/display entries, not removed
    # graphics builders. Their scheduler and ordinary calls remain legal.
    for pc in (0x33dc68,0x33eb50,0x33ef60,0x33f350):
        work=f'unit_008F(c, {slots[pc]}u, depth + 1u);' if transfer=='call' else f'c.pc = 0x{pc:x}u; return;'
        validate_retired_calls({'unit_008F.cpp':dispatch,'unit_0001.cpp':work})
