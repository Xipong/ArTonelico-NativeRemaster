"""Bind the retained late-frame particle writers to retail assets and compiled AOT."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from collections import Counter
from hashlib import sha256
import json
import os
import struct
import subprocess
from zipfile import ZipFile

import pytest

from test_battle_particle_source import ENGINE, ROOT, RUNTIME
from test_native_battle_pointer import HARNESS, wrap

sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import decompress_lzr, read_elf_index
from asset_registry import fp_tables
from instrument_authored_effect_units import PARTICLE_ELF_WORDS, graph_unit
from instrument_effect_asset_units import authenticate_elf, body, instrument_unit
from resource_profile import load_profile

ROWS = {
    231: ('eff_1', 15, 30522, 7229216, '528f7fd317dcef0003efb92c82be4f3a5164fcc1d6d5357437c2b34702b4b5bc'),
    232: ('eff_2', 17, 24500, 4639104, '56572a29b6119f5e293f259b9a07ce52937b103b945dc8c9fd189bf83accad56'),
}


def fields(line):
    return dict(f.split('=', 1) for f in line.split()[1:])


def test_late_particle_ingress(tmp_path):
    receipt = os.getenv('AT1_LATE_PARTICLE_RECEIPT')
    data = os.getenv('AT1_EFFECT_DATA')
    generated = os.getenv('AT1_SYSTEM_MENU_GENERATED')
    if not receipt or not data or not generated:
        pytest.skip('requires retained public probe/binary census, retail data, and pinned AOT')
    receipt, data, generated = map(Path, (receipt, data, generated))
    with ZipFile(receipt / 'public-probe.zip') as archive:
        probe = json.loads(archive.read('public-probe.json'))
        assert probe['runner_sha256'] == 'de7e6672cca70cb061b590b1f53d6c402b060775095895584ee942e1b93f311d'
        assert probe['gpu_backend']['actual'] == 'dx12'
        lines = archive.read('native.log').decode().splitlines()
    binds = [fields(line) for line in lines if line.startswith('[material-owner] kind=bind marker=33150 ')]
    owned = [v for v in binds if v['owner']=='aot']
    assert len(binds)==334 and len(owned)==294
    assert Counter((v['id'],v['ra']) for v in owned)=={('231','162604'):129,('231','16267c'):2,
                                                   ('232','162604'):160,('232','16267c'):3}
    assert len({(v['pos'],v['off']) for v in owned})==len(owned)
    assert all(v['path']=='3' and v['pc']=='1626c0' for v in owned)
    assert {(v['id'], v['desc'], v['tex0']) for v in owned} == {
        ('231','af0ba0','20059285dd30b7c0'), ('232','af0ce0','20059205dd30b780')}
    # Same original queue position, exactly one 11-QWC rotated writer apart.
    # This binds the mixed AOT control below to a recurring source unit, not
    # to a claim that adjacent render-target or palette state was identical.
    writers = {(v['pos'], int(v['off'])): v['id'] for v in owned}
    assert sum(writers.get((pos, 192)) == '232'
               for (pos, off), image in writers.items() if off == 16 and image == '231') == 126
    # The old probe does not track these leases, so zero is unknown.
    assert all(v['generation']=='0' for v in owned)
    rows = [fields(line) for line in lines if line.startswith('[material-census] kind=asset ')]
    elf = data / 'boot.elf'
    raw = elf.read_bytes()
    image = authenticate_elf(raw)
    for pc, word in PARTICLE_ELF_WORDS.items():
        assert struct.unpack('<I', image.read(pc,4))[0] == word
    rpk = data / 'assets/RPK.BIN'
    ((ordinal, pack, _, _, members),) = (x for x in fp_tables(raw,read_elf_index(raw,rpk.stat().st_size),load_profile())
                                          if x[1].name=='fpack/effect.fp')
    assert ordinal == 2490
    textures = []
    with rpk.open('rb') as fp, (receipt / 'material-origin.bin').open('rb') as binary:
        for id_, (name, member, ee, offset, digest) in ROWS.items():
            path = f'res/TIM/effect/{name}.tm2'
            id_word, _, name_ptr = struct.unpack('<III', image.read(0x4373a0 + (id_-231)*12, 12))
            assert id_word == id_ and image.cstring(name_ptr,64) == path.encode()+b'\0'
            assert members[member].name == path+'.lzr'
            fp.seek(pack.offset+members[member].offset)
            tim = decompress_lzr(fp.read(members[member].size), maximum_size=0x4440)
            assert sha256(tim).hexdigest()==digest and len(tim)==0x4440
            row, = (v for v in rows if v['id']==str(id_))
            assert (row['ee'],row['ra'],row['bytes'],row['offset'],row['sha256'],row['stored']) == (
                str(ee),'10cafc','17472',str(offset),digest,'1')
            binary.seek(offset)
            assert binary.read(len(tim))==tim
            texture=tmp_path/(name+'.tm2'); texture.write_bytes(tim); textures.append(texture)

    def unit(n):
        return (generated/f'unit_{n}.cpp').read_text(encoding='ascii')

    # Use the real transformations on the actual producer/parser and execute
    # the resulting native source. Only external calls not owned here are stubbed.
    raw_particle = unit('0018')
    hooked = graph_unit('unit_0018.cpp',raw_particle)
    with pytest.raises(ValueError,match='particle AOT body drift'):
        graph_unit('unit_0018.cpp', raw_particle.replace('L_00162688:\n','L_00162688:\n    /* drift */\n',1))
    parser = instrument_unit('unit_0003.cpp',unit('0003'))
    asset = body(parser,0x10d520,0x10d804)
    particle = body(hooked,0x1622bc,0x162878)
    direct = body(hooked,0x1635e4,0x16369c)
    units = ''.join(wrap(name,text) for name,text in (
        ('run_particle',particle), ('run_list',direct), ('run_parser',asset),
        ('run_unload',body(parser,0x10d0b0,0x10d148)),
        ('run_cos',body(unit('00B2'),0x3cae98,0x3caf48)),
        ('run_math',body(unit('00B3'),0x3cf198,0x3cf2e8)),
    ))
    prefix = HARNESS[:HARNESS.index('namespace bp=')].replace(
        'if(reg!=16)', 'if(reg==22)return c.vu0.q;if(reg!=16)', 1)
    cpp=tmp_path/'late-particle.cpp'
    cpp.write_text(prefix + '#include "late_particle_ingress_cpu.inc"\nnamespace ps2 {\n' + units + '\n}\n')
    exe=tmp_path/'late-particle'
    subprocess.run([os.getenv('AT1_EFFECT_TRACE_CXX','clang++'),'-std=c++20','-O1','-ffp-contract=off',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',RUNTIME,'-I',ENGINE/'include',
                    '-I',ROOT/'tests',cpp,RUNTIME.parent/'src/at1_native_effect_assets.cpp','-o',exe],check=True,timeout=60)
    subprocess.run([exe,elf,*textures],check=True,timeout=30)
