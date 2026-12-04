"""Installed RPK -> exact retained HSE allocation -> two pre-GIF source poses."""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
from zipfile import ZipFile

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import artonelico_resources as ar
from install_rpk_assets import ARCHIVE_BYTES
from asset_registry import fp_tables
from native_state_layout import RAM_SIZE
from resource_profile import load_profile, validate_elf

ASSETS = {
    'M21B_01WA.hse': (0, '71deb8d3453fba25afab6d6683952f8773d2a4d02d370f3332bcc619ec7ccce9'),
    'M21B_05EX1.hse': (4, 'a1b79bde2e1973b66ff062ca1433b03bb889d1a264d2bf8263f76735c38e07cb'),
    'm21b_09.tim': (18, 'e0a773c15156ea3d2a0113febf423cd60adec54a10ca958ccd4f5a8be5e0b429'),
    'm21b_10.tim': (19, '167f0d6976794e886f67e19cc7f377dc2d68a70fbf5e7b3cfda2b046cd17980c'),
    'm21b_12.tim': (21, 'fdef991c1c1ea75560383e455a8ebd5618cafcf3bfbf3319e1d0387fecb8bb99'),
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def capture(logs, run, file, digest):
    file = logs/run/'kept/out'/file
    with file.open('rb') as source:
        assert hashlib.file_digest(source,'sha256').hexdigest()==digest
    return ZipFile(file)


def archived_battle_ee(logs: Path, frame: int, *, include_ram: bool = True):
    # The pinned evidence predates the resource prefix in current saves.
    # Read its original v11 EE envelope only, without invoking the PLAYER loader.
    with capture(logs,'at-v16g-campaign-continue-6e28cb67c83b4db6a3a14bf195278c43','campaign-evidence.zip',
                 'd3ef1ed7d91c539932f92dae10231648cb949ea4d841e64e78a7dcec8ddbdbf9') as archive:
        member, = [name for name in archive.namelist() if name.endswith(f'f{frame:06d}/report.state')]
        with archive.open(member) as source:
            assert source.read(20)==b'PS2STATE\x0b\0\0\0ee\0\0\0\0\0\0'
            cpu = source.read(1456)
            assert len(cpu)==1456
            ram_offset = source.tell()
            source.seek(ram_offset + RAM_SIZE + 16384 + 16)
            assert struct.unpack('<Q',source.read(8))==(frame,)
            if not include_ram:
                return cpu, b''
            source.seek(ram_offset)
            ram = source.read(RAM_SIZE)
            assert len(ram)==RAM_SIZE
            return cpu, ram


def extract_hse_effect_sources(tmp_path):
    data_dir, retained = (os.environ.get(k,'') for k in ('AT1_EFFECT_DATA','AT1_RETAINED_RUNS'))
    if not data_dir or not retained:
        pytest.skip('set AT1_EFFECT_DATA and AT1_RETAINED_RUNS for private retail fixture')
    data, logs = Path(data_dir), Path(retained)
    with capture(logs,'at1-native-engine-effect-author-live-5dc2b02954aa4925bb77d8c365a79a3d','public-probe.zip',
                 '4502b12a0f04c97141b5d0c57255d13e9325bf1f41942453c1b8d684a90bbe0d') as z:
        green = z.read('native.log').decode()
    with capture(logs,'at1-native-engine-second-effect-author-cd5edd6aa64941fba3261edd680fe92c','public-probe.zip',
                 '3c255a8eed524c2e1d2a480a96f9647d0594ac66f970ebc465c929853f6929ff') as z:
        blue = z.read('native.log').decode()
    assert green.count('hse_table=01407430 animation=4 cel=31 target=3800')==16
    assert all(f'hse_table=01407430 animation=0 cel={cel} target=3740' in blue for cel in range(19,23))
    actor_route = re.compile(r'kind=dispatch ee=\d+ ra=(\w+) sp=\w+ owner=(\w+) entry=(\w+) mode=(\d+)')
    assert set(actor_route.findall(green))=={('001db8e8','015f52d0','01649240','17')}
    assert set(actor_route.findall(blue))=={('001db8e8','015f52d0','01649240','5')}

    elf = (data/'boot.elf').read_bytes()
    profile = load_profile()
    image = validate_elf(elf,profile)
    pack_path = data / 'assets/rpk/fpack/M21B.fp'
    roots = ar.read_elf_index(elf,ARCHIVE_BYTES)
    row, = [r for r in fp_tables(elf,roots,profile) if r[1].name=='fpack/M21B.fp']
    ordinal,root,_,_,members = row
    assert ordinal==2344 and root.offset==0x4ac50800
    with pack_path.open('rb') as source:
        pack = source.read(root.size)
    assert sha(pack)=='c77661fe94b4e5a3cc2b96a2c398d1e5169899bb49e629c32fe4f240e2e30819'
    blobs = {}
    for name,(ordinal,digest) in ASSETS.items():
        asset = members[ordinal]
        assert asset.name=='anm/M21B/'+name+'.lzr'
        blobs[name] = ar.decompress_lzr(pack[asset.offset:asset.offset+asset.size],maximum_size=1<<20)
        assert sha(blobs[name])==digest
        (tmp_path/name).write_bytes(blobs[name])

    # This independent, older snapshot authenticates the actual actor's loaded
    # asset bytes and image IDs. It is not the RAM state of either live replay.
    _, ram = archived_battle_ee(logs, 32000)
    u32 = lambda address: struct.unpack_from('<I',ram,address)[0]
    actor = u32(0x863dd0)+0xdfee0
    assert u32(actor+32)==1 and u32(actor+40)==110
    sprite = actor+28080
    table = u32(sprite+8)
    for animation,name in ((0,'M21B_01WA.hse'),(4,'M21B_05EX1.hse')):
        descriptor = table+animation*20
        blob = blobs[name]
        assert ram[descriptor]==blob[3]
        commands = u32(descriptor+4)
        start = commands-12
        assert ram[start:start+len(blob)]==blob
        groups = u32(descriptor+12)
        parts = u32(descriptor+16)
        cels = (19,20,21,22) if animation==0 else (31,)
        for cel in cels:
            group, = struct.unpack_from('<H',ram,commands+cel*10)
            count = ram[groups+group]
            assert count==(19 if animation==0 else 3)
            parts_pointer = u32(parts+group*4)
            part_offset = 12+((blob[3]*10+3)&~3)+((blob[4]+3)&~3) + 28*sum(ram[groups:groups+group])
            assert parts_pointer==start+part_offset
            assert ram[parts_pointer:parts_pointer+count*28]==blob[part_offset:part_offset+count*28]
    slots = ram[sprite+52:sprite+116]
    (tmp_path/'slots.bin').write_bytes(slots)
    for slot,image_id,name in ((7,3805,'m21b_09.tim'),(8,3806,'m21b_10.tim'),(10,3808,'m21b_12.tim')):
        assert struct.unpack_from('<h',slots,slot*2)==(image_id,)
        num,_,ptr = struct.unpack_from('<III',elf,0x462698+image_id*12)
        assert num==image_id and image.cstring(ptr,64)==('anm/M21B/'+name+'\0').encode()

    return tuple(tmp_path/name for name in ('M21B_01WA.hse','M21B_05EX1.hse','slots.bin',
                                             'm21b_09.tim','m21b_10.tim','m21b_12.tim'))


def test_native_hse_effect_sources(tmp_path):
    assets = extract_hse_effect_sources(tmp_path)
    exe = tmp_path/'hse-source'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-I'+str(ROOT/'upstream/runtime/engine/include'),
                    '-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),
                    str(ROOT/'tests/rendering/effects/effect_hse_source_cpu.cpp'),'-o',str(exe)],check=True)
    subprocess.run([exe,*assets],check=True)


def test_indexed_palette_encoding(tmp_path):
    exe = tmp_path/'palette-encoding'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O1','-UNDEBUG','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-I'+str(ROOT/'upstream/runtime/engine/include'),
                    '-I'+str(ROOT/'upstream/runtime/runtime/src/render/gpu'),
                    str(ROOT/'tests/rendering/effects/effect_hse_source_cpu.cpp'),'-o',str(exe)],check=True)
    subprocess.run([exe],check=True)
