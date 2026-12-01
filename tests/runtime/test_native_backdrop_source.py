"""Actual backdrop AOT calls preserve image bytes, draw operands and yield order."""
from pathlib import Path
import hashlib
import os
import re
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_menu_keyboard_units as menu
import inspect_title_strip_sources as retail


def test_retail_backdrop_source(raw_aot,tmp_path):
    elf=Path(os.environ['AT1_ELF']);source=retail.Source(elf.read_bytes())
    raw={n:(raw_aot/f'unit_{n}.cpp').read_text() for n in ('000C','000D')}
    menu.original_unit('unit_000D.cpp',raw['000D'])
    assert hashlib.sha256(raw['000C'].encode()).hexdigest()=='0cdb320001361f4c284a4b169fb4998122697429742410763670cd10bacae09f'
    def body(unit,spans,extra=''):
        text=raw[unit];chunks=[text[text.index(f'\nL_{a:08X}:\n'):text.index(f'\nL_{b:08X}:\n')] for a,b in spans]
        code='\nthrow std::runtime_error("source fell through");\n'.join(chunks)
        labels=set(re.findall(r'^L_([0-9A-F]+):',code,re.M))
        cases=[m[0] for m in re.finditer(r'^    case \d+u: goto L_([0-9A-F]+);$',text,re.M) if m[1] in labels]
        return f'void unit_{unit}(Cpu &c,unsigned entry,unsigned depth) {{switch(entry) {{{"".join(cases)}{extra}default: throw std::runtime_error("foreign AOT entry");}}\n{code}\n}}\n'
    constructors=body('000C',[(0x133d20,0x133e94)])
    baseline=body('000D',[(0x134590,0x1348d0),(0x134d30,0x1351ac)],'case 131u:transfer(c);return;')
    retired={f'unit_{n}.cpp':v.encode() for n,v in raw.items()}
    retired['unit_000D.cpp']=menu.bind_backdrop_sources(raw['000D']).encode()
    menu.retire_backdrop_transfers(retired)
    tail_source=retired['unit_000C.cpp'].decode()
    tail_source=tail_source[tail_source.index('L_00133C40:\n'):tail_source.index('L_00133C58:\n')]
    constructor_tail='void native_constructor_tail(Cpu &c){'+tail_source+'}\n'

    resume=[]
    for label in ('001346D4','00134838'):
        entry=re.search(rf'^    case (\d+)u: goto L_{label};$',raw['000D'],re.M)[1]
        resume.append(f'case 0x{label}u:unit_000D(c,{entry},0);return;')
    tail='void resume_backdrop(Cpu &c){switch(c.pc){'+''.join(resume)+'default:throw std::runtime_error("foreign resume");}}'
    desc='void initialize_descriptors(bool shifted){\n'
    for shift in (False,True):
        desc+=f'if(shifted=={str(shift).lower()}){{\n'
        for row in retail.descriptors(source,(11,7) if shift else (0,0))[0]:
            d=int(row['descriptor'],16)
            for off,key in [(16,'uv0_12_4'),(32,'xy0_12_4'),(48,'uv1_12_4'),(64,'xy1_12_4')]:
                for i,v in enumerate(row[key]):desc+=f'st32({d+off+i*4}u,{v}u);\n'
            desc+=f'st32({d+80}u,1u);\n'
        desc+='}\n'
    desc+='}\n'
    bins=[]
    for native in (False,True):
        implementation=menu.bind_backdrop_sources(baseline) if native else baseline
        implementation=implementation.replace('#include "at1_backdrop_source.hpp"\n','')
        (tmp_path/'retail_backdrop.inc').write_text(desc+constructors+implementation+tail+constructor_tail)
        binary=tmp_path/('native' if native else 'original')
        r=subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined',
            '-fno-sanitize-recover=all','-fno-omit-frame-pointer','-no-pie',f'-DPATCHED={int(native)}',
            '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(tmp_path),
            str(ROOT/'tests/native_backdrop_source_cpu.cpp'),'-o',str(binary)],capture_output=True,text=True,timeout=90)
        assert r.returncode==0,r.stderr
        bins.append(binary)
    env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0'}
    for alpha,tint,bank in [(0,0,0),(64,1,1),(127,0,1),(128,0,0),(128,0,1),(128,1,1)]:
        runs=[subprocess.run([str(binary),str(elf),str(alpha),str(tint),str(bank),'normal'],env=env,capture_output=True,text=True,timeout=10) for binary in bins]
        assert all(r.returncode==0 for r in runs),'\n'.join(r.stdout+r.stderr for r in runs)
        assert runs[0].stdout==runs[1].stdout,'\n'.join(r.stdout for r in runs)
    drift=subprocess.run([str(bins[1]),str(elf),'64','1','1','drift'],env=env,capture_output=True,text=True,timeout=10)
    assert drift.returncode==0 and 'PASS drift' in drift.stdout,drift.stdout+drift.stderr
