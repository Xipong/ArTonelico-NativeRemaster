"""Run actual effect emission continuations and compare retail geometry."""
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess
import sys
import pytest
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_effect_mesh_units as source
import instrument_texture_residency_units as residency


def test_native_effect_mesh(tmp_path):
    folder=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not folder or not elf.is_file():pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    image=elf.read_bytes()
    assert hashlib.sha256(image).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    old={n:(Path(folder)/n).read_text() for n in source.SPANS}
    new={n:source.instrument_unit(n,v,image) for n,v in old.items()}
    new={n:residency.instrument_unit(n,v,image) for n,v in new.items()}
    units=sorted({n for v in old.values() for n in re.findall(r'\b(unit_[0-9A-F]{4})\(c,',v)})
    code='namespace proof {\n'+''.join(f'void {n}(ps2::Cpu&,unsigned,unsigned);\n' for n in units)+'}\n'
    code+='namespace oracle {using namespace ps2;using namespace proof;\n'
    for role,files in [('retail',old),('native',new)]:
        for name,value in files.items():
            body=''.join(source.part(value,a,b) for a,b,*_ in source.SPANS[name])
            labels=re.findall(r'^L_([0-9A-F]{8}):',body,re.M)
            cases=''.join(f'case 0x{pc}:goto L_{pc};\n' for pc in labels)
            code+=f'void {role}{name[5:9]}(Cpu &c,unsigned depth){{switch(c.pc&~kUnwind){{{cases}default:throw std::runtime_error("unexpected effect mesh continuation");}}\n'+body+'}\n'
    code+='}\nnamespace proof {\n'
    for name in units:
        text=(Path(folder)/(name+'.cpp')).read_text()
        cases=''.join(f'case {i}:return 0x{pc};' for i,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',text))
        code+=f'unsigned pc_{name}(unsigned entry){{switch(entry){{{cases}default:throw std::runtime_error("callback entry");}}}}\n'
        code+=f'void {name}(Cpu &c,unsigned i,unsigned){{callback(c,pc_{name}(i));}}\n'
    code+='}\n'
    (tmp_path/'effect_mesh_authors.inc').write_text(code)
    binary=tmp_path/'effect-mesh-source'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-ffp-contract=off',
        '-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-label','-Wno-unused-parameter',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        *['-I'+str(p) for p in (tmp_path,ROOT/'native',ROOT/'tests',ROOT/'upstream/runtime/runtime/include')],
        str(ROOT/'tests/rendering/geometry/native_effect_mesh_cpu.cpp'),'-o',str(binary)]
    subprocess.run(command,check=True,timeout=180)
    subprocess.run([str(binary),str(elf)],check=True,timeout=90,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
