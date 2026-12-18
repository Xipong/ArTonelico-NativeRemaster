"""Actual clipped/fogged UI authors produce native geometry without packets."""
from pathlib import Path
import hashlib
import os
from aot_slices import pc_dispatch
from ui_component import AOT, ASAN, GC, RUNTIME, component, run_native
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
            dispatch = pc_dispatch(part, 'throw std::runtime_error("unexpected UI leaf continuation");')
            code += f'void {role}_{i}(Cpu &c,unsigned depth){{unsigned pc=c.pc&~kUnwind;\n{dispatch}\n{part}}}\n'
    (tmp_path / 'ui_leaf_authors.inc').write_text(code)
    program = component('native_ui_leaf_source', includes=(tmp_path, 'native', 'tests', RUNTIME),
                        flags=(*AOT, '-Wno-unused-parameter', *GC))
    run_native(program.build(tmp_path / 'ui-leaf-source'), elf, timeout=60, environment=ASAN)
