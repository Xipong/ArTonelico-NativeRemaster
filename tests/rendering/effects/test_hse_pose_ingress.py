"""Controlled JP retail HSE loaders and 2D producer; no save, GIF decoder or GPU."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os
import struct
import subprocess

import pytest
from test_native_animation_timing import ROOT, ar, asset_registry, resource_profile, source_unit

ENGINE = ROOT / 'upstream/runtime/engine'
RUNTIME = ROOT / 'upstream/runtime/runtime'
PINS = {
    '0003': '388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b',
    '0009': '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818',
    '000A': '8d528cccc6833abaae878ccb6eeadb0a86068796f5fef5a7930f662890de675b',
    '00B2': '7be5e4f0af48c0b6ef4662fd2a19899558e6ca45e598233737b358910fafe67e',
    '00B3': '8f37e86dfe21f70054cca053e59cf824c8a0eb4465d092b60b13e12c987451c8',
}
PACKS = {
    'fpack/B01.fp': (2739, '8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2'),
    'fpack/M21B.fp': (2344, 'c77661fe94b4e5a3cc2b96a2c398d1e5169899bb49e629c32fe4f240e2e30819'),
}


def retail_assets(data, output):
    elf_path = data/'boot.elf'
    elf = elf_path.read_bytes()
    assert hashlib.sha256(elf).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    profile = resource_profile.load_profile()
    image = resource_profile.validate_elf(elf,profile)
    rpk = data/'assets/RPK.BIN'
    roots = ar.read_elf_index(elf,rpk.stat().st_size)
    got = set()
    with rpk.open('rb') as f:
        for ordinal, pack, _, _, members in asset_registry.fp_tables(elf,roots,profile):
            if pack.name not in PACKS:
                continue
            f.seek(pack.offset)
            data = f.read(pack.size)
            assert PACKS[pack.name] == (ordinal, hashlib.sha256(data).hexdigest())
            for m in members:
                if not m.name.endswith(('.hse.lzr','.tim.lzr')):
                    continue
                path = output/m.name.removesuffix('.lzr')
                path.parent.mkdir(parents=True,exist_ok=True)
                path.write_bytes(ar.decompress_lzr(data[m.offset:m.offset+m.size],maximum_size=1<<20))
            got.add(pack.name)
    assert got == PACKS.keys()
    # The generated actor loader consumes these exact FILE names and image ID
    # arrays. Check both resource IDs independently of the controlled transforms.
    for rid, expected in ((0,b'anm/B01/B01_01INI.hse\0'),(309,b'anm/M21B/M21B_01WA.hse\0')):
        ptr, = struct.unpack_from('<I',elf,image.offset(0x574c88+248*rid+52,4))
        assert image.cstring(ptr,96) == expected
    return elf_path


def test_hse_pose_retail_producer(tmp_path):
    data, generated = (os.environ.get(k,'') for k in ('AT1_EFFECT_DATA','AT1_SYSTEM_MENU_GENERATED'))
    if not data or not generated:
        pytest.skip('requires retail AT1_EFFECT_DATA and exact AT1_SYSTEM_MENU_GENERATED')
    generated = Path(generated)
    assets = tmp_path/'retail'
    elf_path = retail_assets(Path(data),assets)
    for unit, pin in PINS.items():
        assert hashlib.sha256((generated/f'unit_{unit}.cpp').read_bytes()).hexdigest() == pin

    def span(unit, start, end, digest, name):
        original = source_unit(generated/f'unit_{unit}.cpp',unit,start,end,digest)
        return original.replace(f'void unit_{unit}(',f'void {name}(',1)

    draw = span('0009',0x126328,0x126f18,'84146cc968f547e8851091b1697adcc284a2a2f18cd958e0ab82b770ccf78c3c','draw')
    for pc, hook in ((0x126328,'observe_entry(c)'),
                     (0x126790,'writes.push_back({c.r[13].w[0],c.r[19].w[0],c.r[22].w[0],false})'),
                     (0x126abc,'writes.push_back({c.r[13].w[0],c.r[19].w[0],c.r[17].w[0],true})')):
        label = f'L_{pc:08X}:\n'
        assert draw.count(label) == 1
        draw = draw.replace(label,label+f'    {hook};\n')
    code = [draw]
    for unit, start, end, digest, name in (
        ('0009',0x125c00,0x125e80,'75ed32dfeed44aef50cef2dd3f9547c599f0f0900d711c00cb436eb9ac91e939','actor_load'),
        ('000A',0x12a3b0,0x12a3e4,'47051b120d7a171ddfcd13b008b7bb9556625d560c6cce5ab92ae839a994a0d3','row_init'),
        ('000A',0x12a508,0x12a528,'80c7f35654c18f69b3aae4ec5f0353e10a9b63360b0a72fd243768d8ccc59dd6','owner_init'),
        ('000A',0x12a6f4,0x12a9f0,'00ccbfd97232b00dab5184dcae77046d1197f0b92ec54ed74e2fba3bf52b52ad','owner_load'),
        ('000A',0x12ae30,0x12b000,'5c2e78e67dabb98286183d2f50a3ff39e01ec066c3a52eb34f01bf7ed8e478d0','hse_load'),
        ('0003',0x10e194,0x10e264,'531f6ca6d77b6eb3a0ee58b697a87ac9bb5e7e81636cee166ee4f61dda5173b2','texclut'),
        ('0003',0x10e6b8,0x10e79c,'9a5eded765be97928f5e943edfc47b747e82aa820e166686977e58c4d8625288','set_alpha'),
        ('0003',0x10ecdc,0x10ed04,'8d41ab5ce309031b069a9e27307d19ecbb29a12cffca6b9767fac0d5bc7c029d','wrap_alpha'),
        ('00B2',0x3cae98,0x3cb018,'df4c8c80bb944abe2ae1a6a7b90b7f4fc9ee41cb51f75d1d32860128653da5a4','unit_00B2'),
        ('00B3',0x3cdec0,0x3ce258,'d497e16afc9d049aebd42c36905e17151dbf7bae3223eabd44a0c43da7f6c18d','reduction'),
        ('00B3',0x3cf198,0x3cf2e8,'b6c0e169a680ff28814c281748e2e11e0ff29f141511e551de73e98a469c292e','cosine'),
        ('00B3',0x3cfb08,0x3cfc00,'4c532e84d571ab565878998e9f10220b96bec73a29b7a2a58f74acaf77db392a','sine'),
    ):
        code.append(span(unit,start,end,digest,name))
    (tmp_path/'hse_pose_retail_units.hpp').write_text(''.join(code))
    exe = tmp_path/'hse-pose-ingress'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O1','-g','-ffp-contract=off',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',tmp_path,
                    '-I',RUNTIME/'include','-I',ENGINE/'include',ROOT/'tests/rendering/effects/hse_pose_ingress_cpu.cpp',
                    ENGINE/'hse_geometry.cpp',RUNTIME/'src/at1_native_effect_assets.cpp','-o',exe],check=True,timeout=90)
    subprocess.run([exe,elf_path,assets],check=True,timeout=30)
