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
import instrument_screen_backdrop_units as backdrop
import inspect_title_strip_sources as retail


def test_retail_backdrop_source(raw_aot,tmp_path):
    elf=Path(os.environ['AT1_ELF']);source=retail.Source(elf.read_bytes())
    raw={n:(raw_aot/f'unit_{n}.cpp').read_text() for n in ('000C','000D')}
    menu.original_unit('unit_000D.cpp',raw['000D'])
    assert hashlib.sha256(raw['000C'].encode()).hexdigest()=='0cdb320001361f4c284a4b169fb4998122697429742410763670cd10bacae09f'
    def body(unit,spans,extra='',text=None):
        text=raw[unit] if text is None else text
        chunks=[text[text.index(f'L_{a:08X}:\n'):text.index(f'L_{b:08X}:\n')] for a,b in spans]
        code='\nthrow std::runtime_error("source fell through");\n'.join(chunks)
        labels=set(re.findall(r'^L_([0-9A-F]+):',code,re.M))
        cases=[m[0] for m in re.finditer(r'^    case \d+u: goto L_([0-9A-F]+);$',text,re.M) if m[1] in labels]
        return f'void unit_{unit}(Cpu &c,unsigned entry,unsigned depth) {{switch(entry) {{{"".join(cases)}{extra}default: throw std::runtime_error("foreign AOT entry");}}\n{code}\n}}\n'
    constructors=body('000C',[(0x133d20,0x133e94)])
    baseline=body('000D',[(0x134590,0x1348d0),(0x134d30,0x1351ac)],'case 131u:transfer(c);return;')
    retired={f'unit_{n}.cpp':v.encode() for n,v in raw.items()}
    retired['unit_000D.cpp']=menu.bind_backdrop_sources(menu.transform_unit('unit_000D.cpp',raw['000D'])).encode()
    menu.retire_backdrop_transfers(retired)
    for name in retired:
        retired[name]=backdrop.instrument_unit(name,retired[name].decode(),elf.read_bytes()).encode()
    native_paint=body('000D',[(0x134590,0x1348d0)],text=retired['unit_000D.cpp'].decode())
    native_paint=re.sub(r'^    ps2::at1_desktop_pointer::session\(\)\.menu_keyboard_observe\([^\n]+\n','',native_paint,flags=re.M)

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
        implementation=native_paint if native else baseline
        implementation=implementation.replace('#include "at1_backdrop_source.hpp"\n','')
        (tmp_path/'retail_backdrop.inc').write_text(desc+constructors+implementation+tail)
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
    routes=[subprocess.run([str(binary),str(elf),'64','1','1','retained','18b950','0'],
        env=env,capture_output=True,text=True,timeout=10) for binary in bins]
    assert all(run.returncode==0 for run in routes),''.join(run.stdout+run.stderr for run in routes)
    assert routes[0].stdout==routes[1].stdout
    drift=subprocess.run([str(bins[1]),str(elf),'64','1','1','drift'],env=env,capture_output=True,text=True,timeout=10)
    assert drift.returncode==0 and 'PASS drift' in drift.stdout,drift.stdout+drift.stderr
    ui_callers=(
        '2beef4','2befd8','2cda6c','2cdd34','2d34f0','2d3710','30bfcc','30c744',
        '2c2808','2c6530','2c8308','30db3c','2d418c','2d494c','2d6660','2d69c0','2d6d88',
    )
    # Field and full-image Gallery share the author and retain their aperture.
    for caller in (*ui_callers,'18b950','2d7364'):
        for alpha,tint in ((128,0),(128,1),(64,1)):
            run=subprocess.run([str(bins[1]),str(elf),str(alpha),str(tint),'1','normal',
                caller,str(int(caller in ui_callers))],env=env,capture_output=True,text=True,timeout=10)
            assert run.returncode==0,run.stdout+run.stderr
    classic=subprocess.run([str(bins[1]),str(elf),'64','1','1','classic','2beef4','0'],
        env=env,capture_output=True,text=True,timeout=10)
    assert classic.returncode==0,classic.stdout+classic.stderr


def test_retail_backdrop_owner_and_rgb_pack(raw_aot,tmp_path):
    import instrument_screen_ui_units as ui
    elf=Path(os.environ['AT1_ELF']);data=elf.read_bytes()
    raw={n:(raw_aot/f'unit_{n}.cpp').read_text() for n in ('0002','0004','000C','000D')}
    observed={f'unit_{n}.cpp':v.encode() for n,v in raw.items()}
    observed['unit_000D.cpp']=menu.bind_backdrop_sources(menu.transform_unit('unit_000D.cpp',raw['000D'])).encode()
    menu.retire_backdrop_transfers(observed)
    observed['unit_0004.cpp']=ui.instrument_unit('unit_0004.cpp',raw['0004'],data).encode()
    for name in observed:
        observed[name]=backdrop.instrument_unit(name,observed[name].decode(),data).encode()

    def author(unit,text,spans,extra=''):
        chunks=[]
        for first,last in spans:
            a=text.index(f'L_{first:08X}:\n')
            b=text.index(f'L_{last:08X}:\n') if last else text.index('\n}',a)
            chunks.append(text[a:b])
        code='\nthrow std::runtime_error("owner fell through");\n'.join(chunks)
        labels=set(re.findall(r'^L_([0-9A-F]+):',code,re.M))
        cases=''.join(m[0] for m in re.finditer(r'^    case \d+u: goto L_([0-9A-F]+);$',text,re.M) if m[1] in labels)
        return f'void unit_{unit}(Cpu &c,unsigned entry,unsigned depth){{switch(entry){{{cases}{extra}default:check(false,"foreign owner entry");}}\n{code}\n}}\n'

    code=[]
    for role,contents in [('original',raw),('native',{n:observed[f'unit_{n}.cpp'].decode() for n in raw})]:
        code.append(f'namespace {role} {{\nvoid unit_000C(Cpu &,unsigned,unsigned);void unit_000D(Cpu &,unsigned,unsigned);\n')
        code.append(author('0002',raw['0002'],[(0x109f70,0x10a064)]))
        code.append(author('000C',contents['000C'],[(0x133b5c,0x133cc8),(0x133e94,None)],
            'case 331u:legacy_chain(c);return;'))
        code.append(author('000D',contents['000D'],[(0x134000,0x134040),(0x13427c,0x134380),
            (0x134cd0,0x134d30),(0x13520c,0x135474)]))
        if role=='native':code.append(author('0004',contents['0004'],[(0x111844,0x1119f0)]))
        code.append('}\n')
    (tmp_path/'backdrop_owner_authors.inc').write_text(''.join(code))
    binary=tmp_path/'backdrop-owner'
    result=subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-ffp-contract=off',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(tmp_path),
        str(ROOT/'tests/native_backdrop_owner_cpu.cpp'),'-o',str(binary)],capture_output=True,text=True,timeout=90)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=45,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0'})
    assert result.returncode==0,result.stdout+result.stderr
    print(result.stdout.strip())
