"""Resident world-space battle particles."""
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from test_native_battle_pointer import HARNESS
ENGINE=ROOT/'upstream/runtime/engine'
RUNTIME=ROOT/'upstream/runtime/runtime/include'
sys.path.insert(0,str(ROOT/'tools'))


def source_fixture(tmp_path):
    generated=os.getenv('AT1_SYSTEM_MENU_GENERATED','')
    elf=os.getenv('AT1_ELF','')
    if not generated or not elf:
        pytest.skip('requires pinned retail ELF and original generated AOT')
    generated=Path(generated)
    from instrument_authored_effect_units import graph_unit,body
    raw=(generated/'unit_0018.cpp').read_text(encoding='ascii')
    assert sha256(raw.encode()).hexdigest()=='92d63f8cad9ca1bab46ead31f7a4b43f486cade7339fbf78c8a4b9eb3f7eda18'
    native=graph_unit('unit_0018.cpp',raw)
    leaf=body(raw,0x1622bc,0x162878)
    assert sha256(leaf.encode()).hexdigest()=='35c5990731b998cccb54f86363646c4211380bfe828b960d2ac643eb70d8e557'
    leaf=leaf.replace('\nL_001626E8:\n','\nL_001626E8:\n    observed_cos=c.f[0];\n')
    native_leaf=body(native,0x1622bc,0x162878)
    assert 'vu::' not in native_leaf and '0x003CAE98u' not in native_leaf
    entries=''.join(line+'\n' for line in raw.splitlines() if
                    (m:=re.match(r'    case \d+u: goto (L_[0-9A-F]{8});$',line)) and
                    f'\n{m[1]}:\n' in native_leaf)
    # Actual source projection and physical update, with source capture before
    # the first camera multiplication. The camera matrix itself comes from
    # the original matrix helper below, independent of native source code.
    project=body(native,0x163460,0x16353c)
    terminal='    st128((c.r[14].w[0]) & ~15u, c.vu0.vf[5]);\n'
    assert project.count(terminal)==1
    project=project[:project.index(terminal)+len(terminal)]
    physics=body(raw,0x162878,0x162954)
    spawn=body(native,0x162b24,0x1631c4)
    terminal='    st32((c.r[20].w[0] + 4u), c.r[15].w[0]);\n'
    spawn=spawn[:spawn.index(terminal)+len(terminal)]+'return;\nL_001630DC: std::abort();\n'
    clear=body(native,0x161e5c,0x161ec8)
    matrices=(generated/'unit_0090.cpp').read_text(encoding='ascii')
    compose=body(matrices,0x341c70,0x341cb8)
    trig=(generated/'unit_00B2.cpp').read_text(encoding='ascii')
    cos=body(trig,0x3cae98,0x3caf48)
    kernel=body((generated/'unit_00B3.cpp').read_text(encoding='ascii'),0x3cf198,0x3cf2e8)
    prefix=HARNESS[:HARNESS.index('namespace bp=')].replace(
        'if(reg!=16)','if(reg==22)return c.vu0.q;if(reg!=16)',1)
    source=tmp_path/'battle-particle.cpp'
    source.write_text(prefix+'#include "battle_particle_source_cpu.inc"\nnamespace ps2 {\n'+
        f'void raw_particle(Cpu &c,unsigned depth) {{{leaf}}}\n'+
        'void native_particle(Cpu &c,unsigned entry,unsigned depth) {switch(entry){'+entries+
        'default:std::abort();}\n'+native_leaf+'}\n'+
        ''.join(f'void {name}(Cpu &c) {{{code}}}\n' for name,code in (
            ('project_particle',project),('advance_physics',physics),('spawn_particle',spawn),('clear_particles',clear),
            ('matrix_product',compose)))+
        f'void unit_00B2(Cpu &c,unsigned entry,unsigned depth) {{assert(entry==278);{cos}}}\n'+
        f'void unit_00B3(Cpu &c,unsigned entry,unsigned) {{assert(entry==327);{kernel}}}\n}}\n')
    return source,Path(elf)


def test_source_vs_original_writer(tmp_path):
    source,elf=source_fixture(tmp_path)
    exe=tmp_path/'particle'
    subprocess.run([os.getenv('AT1_EFFECT_TRACE_CXX','clang++'),'-std=c++20','-O1','-UNDEBUG','-ffp-contract=off',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',RUNTIME, '-I', RUNTIME.parents[1] / 'core/runtime/include','-I',ENGINE/'include',
        '-I',ROOT/'native','-I',ROOT/'tests','-I',RUNTIME.parent/'src', '-I', RUNTIME.parents[1] / 'core/runtime/include'.parent/'src',source,RUNTIME.parent/'src/render/battle_particle_ingress.cpp',
        '-o',exe],check=True,timeout=120)
    subprocess.run([exe,elf],check=True,timeout=30)
