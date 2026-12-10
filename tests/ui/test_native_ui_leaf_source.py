"""Actual clipped/fogged UI authors produce native geometry without packets."""
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess
import sys
import pytest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_screen_ui_leaf_units as source
from native_compilation_fixture import planned_sources


def test_native_ui_leaf_source(tmp_path):
    folder=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not folder or not elf.is_file():pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    image=elf.read_bytes()
    assert hashlib.sha256(image).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    name='unit_0005.cpp'
    old=(Path(folder)/name).read_text()
    ready=planned_sources(folder,elf,('texture_readiness',))
    new=source.instrument_unit(name,ready[name],image)
    code=''
    for role,value in [('retail',old),('native',new)]:
        for i,(first,last) in enumerate(source.SPANS):
            part=source.part(value,first,last)
            labels=re.findall(r'^L_([0-9A-F]+):',part,re.M)
            cases=''.join(f'case 0x{pc}:goto L_{pc};\n' for pc in labels)
            code+=f'void {role}_{i}(Cpu &c,unsigned depth){{switch(c.pc&~kUnwind){{{cases}default:throw std::runtime_error("unexpected UI leaf continuation");}}\n'+part+'}\n'
    (tmp_path/'ui_leaf_authors.inc').write_text(code)
    binary=tmp_path/'ui-leaf-source'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-ffp-contract=off',
        '-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-label','-Wno-unused-parameter',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        *['-I'+str(p) for p in (tmp_path,ROOT/'native',ROOT/'tests',ROOT/'upstream/runtime/runtime/include')],
        str(ROOT/'tests/ui/native_ui_leaf_source_cpu.cpp'),'-o',str(binary)]
    subprocess.run(command,check=True,timeout=120)
    subprocess.run([str(binary),str(elf)],check=True,timeout=60,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
