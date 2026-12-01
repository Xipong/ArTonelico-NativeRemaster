"""Actual capture and curve authors compared with authenticated retail AOT."""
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
import instrument_capture_surface_units as source


def test_native_capture_source(tmp_path):
    folder=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not folder or not elf.is_file():pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    raw=Path(folder);image=elf.read_bytes()
    assert hashlib.sha256(image).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    code=''
    spans=[]
    for unit,first,last,suffix in [('0081',0x306630,0x306f20,'fan'),('0020',0x182cb8,0x183224,'surface')]:
        old=(raw/f'unit_{unit}.cpp').read_text();new=source.instrument_unit(f'unit_{unit}.cpp',old,image)
        spans.extend((name,value,first,last) for name,value in [(f'retail_{suffix}',old),(f'native_{suffix}',new)])
    sdk=(raw/'unit_008F.cpp').read_text()
    spans.extend([('retail_sdk',sdk,0x33d6e0,0x33d9d0),('retail_size',sdk,0x33efc0,0x33f088),
                  ('retail_mode',sdk,0x33d180,0x33d190),
                  ('retail_rectangle',(raw/'unit_0004.cpp').read_text(),0x1119f0,0x111b00)])
    for name,value,first,last in spans:
        part=source.part(value,first,last)
        labels=re.findall(r'^L_([0-9A-F]+):',part,re.M)
        cases=''.join(f'case 0x{pc}:goto L_{pc};\n' for pc in labels)
        code+=f'void {name}(Cpu &c,unsigned depth){{switch(c.pc&~kUnwind){{{cases}default:throw std::runtime_error("unexpected curve continuation");}}\n'+part+'}\n'
    (tmp_path/'capture_authors.inc').write_text(code)
    binary=tmp_path/'capture-source'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-ffp-contract=off',
        '-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-label','-Wno-unused-parameter',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        *['-I'+str(p) for p in (tmp_path,ROOT/'native',ROOT/'upstream/runtime/runtime/include')],
        str(ROOT/'tests/rendering/presentation/native_capture_source_cpu.cpp'),'-o',str(binary)]
    subprocess.run(command,check=True,timeout=120)
    subprocess.run([str(binary),str(elf)],check=True,timeout=60,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
