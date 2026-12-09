"""Resident world-space battle particles."""
from hashlib import sha256
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from test_native_battle_pointer import HARNESS
ENGINE=ROOT/'upstream/runtime/engine'
RUNTIME=ROOT/'upstream/runtime/runtime/include'
sys.path.insert(0,str(ROOT/'tools'))


def case_input(tmp_path, id_=231):
    data = os.getenv('AT1_EFFECT_DATA', '')
    if not data:
        pytest.skip('requires installed retail data')
    from install_rpk_assets import ARCHIVE_BYTES
    from artonelico_resources import read_elf_index, decompress_lzr
    from asset_registry import fp_tables
    from resource_profile import load_profile, validate_elf

    data = Path(data)
    elf = (data / 'boot.elf').read_bytes()
    profile = load_profile()
    image = validate_elf(elf, profile)
    variant, member, digest = {
        231: (1, 15, '528f7fd317dcef0003efb92c82be4f3a5164fcc1d6d5357437c2b34702b4b5bc'),
        232: (2, 17, '56572a29b6119f5e293f259b9a07ce52937b103b945dc8c9fd189bf83accad56'),
    }[id_]
    asset = f'res/TIM/effect/eff_{variant}.tm2'
    texture_id, _, name = struct.unpack_from('<3I', elf, image.offset(0x4373a0+12*(id_-231), 12))
    assert texture_id == id_ and image.cstring(name, 64) == asset.encode()+b'\0'
    pack_path = data / 'assets/rpk/fpack/effect.fp'
    roots = read_elf_index(elf, ARCHIVE_BYTES)
    ordinal, pack, _, _, members = next(x for x in fp_tables(elf, roots, profile) if x[1].name == 'fpack/effect.fp')
    eff = members[member]
    assert ordinal == 2490 and eff.name == asset+'.lzr'
    with pack_path.open('rb') as f:
        f.seek(eff.offset)
        tim = decompress_lzr(f.read(eff.size), maximum_size=1 << 20)
    assert len(tim) == 0x4440 and sha256(tim).hexdigest() == digest
    texture = tmp_path / f'eff{variant}.tm2'
    texture.write_bytes(tim)
    return data / 'boot.elf', texture, tim


def source_fixture(tmp_path):
    generated=os.getenv('AT1_SYSTEM_MENU_GENERATED','')
    elf=os.getenv('AT1_ELF','')
    if not generated or not elf:
        pytest.skip('requires pinned retail ELF and original generated AOT')
    generated=Path(generated)
    from instrument_authored_effect_units import graph_unit,body
    raw=(generated/'unit_0018.cpp').read_text(encoding='ascii')
    assert sha256(raw.encode()).hexdigest()=='f2ccf6590ec6eee1fbdaeafbf409add7e93518990d2cc64007bc2558c4bc5def'
    native=graph_unit('unit_0018.cpp',raw)
    leaf=body(raw,0x1622bc,0x162878)
    assert sha256(leaf.encode()).hexdigest()=='37f4c9f9d6aed9be71fbb271a0693ab5728c7706a3364f5682e15b49e92f0f22'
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
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',RUNTIME,'-I',ENGINE/'include',
        '-I',ROOT/'native','-I',ROOT/'tests','-I',RUNTIME.parent/'src',source,RUNTIME.parent/'src/render/battle_particle_ingress.cpp',
        '-o',exe],check=True,timeout=120)
    subprocess.run([exe,elf],check=True,timeout=30)
