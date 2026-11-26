"""Exact retail Qmap writer -> production DMA/GIF/GS kicks (Linux, no game)."""
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest
from test_battle_hse_gif import source
from test_gpu_present_ack import scope
from test_native_battle_pointer import part, wrap
from test_native_packet_transport import ROOT, RT


@pytest.mark.parametrize('unused', [None])
def test_qmap_atlas_writer(tmp_path, unused):
    private = ROOT.parents[1] / 'builds/ArTonelicoNative/private'
    raw = Path(os.getenv('AT1_QMAP_AOT', os.getenv('AT1_GENERATED',
               str(private/'generated/retail-2f0a3fe2-text-ascii'))))
    elf = Path(os.getenv('AT1_QMAP_ELF', os.getenv('AT1_ELF', str(ROOT/'game-data/boot.elf'))))
    if not (raw/'unit_0017.cpp').is_file() or not elf.is_file():
        pytest.skip('exact retail ELF and raw AOT unavailable')
    sys.path.insert(0,str(ROOT/'tools'))
    import resource_profile as profile
    from instrument_scene_units import QMAP_SIDE_GATES, QMAP_SHADING_ELF, instrument_qmap_atlas
    retail = elf.read_bytes()
    image = profile.validate_elf(retail, profile.load_profile())
    old = (raw/'unit_0017.cpp').read_text()
    new = instrument_qmap_atlas(old,image)
    assert new.count('ps2::at1_qmap_atlas::written_quad(c);') == 1
    for reg, gate in QMAP_SIDE_GATES.items():
        hook = f'    if (!c.r[{reg}].d[0]) ps2::at1_qmap_atlas::stage_side(c, ps2::g_options.widescreen);\n'
        assert new.count(hook + gate) == 1
    with pytest.raises(ValueError, match='Qmap atlas AOT/ELF drift'):
        instrument_qmap_atlas(old.replace('c.budget -= 68;\nL_0015CAB8:', 'c.budget -= 69;\nL_0015CAB8:', 1),image)
    # A native light/color policy must never silently outlive its retail
    # helper, no-op position hook, callback table or numeric constants.
    class ChangedShading:
        def __init__(self, address):
            self.address = address

        def read(self, address, size):
            data = bytearray(image.read(address, size))
            if address == self.address:
                data[0] ^= 1
            return bytes(data)

    for address, _, _ in QMAP_SHADING_ELF:
        with pytest.raises(ValueError, match='Qmap native shading ELF drift'):
            instrument_qmap_atlas(old, ChangedShading(address))
    writer = part(new,0x15c33c,0x15cad0)
    writer = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'test_callee(c,0x\1,\2)',writer)
    cpu = source().rsplit('\nint main(',1)[0]
    # Execute the production render/VU queue arms; queue pumping remains under
    # test control as in the existing actual GS assembly fixture.
    gs = (RT/'src/gs/gs.cpp').read_text()
    system = (RT/'src/system.cpp').read_text()
    case_vu = scope(system, 'case gs::queue::kGifAtlas: {').split('{',1)[1].rsplit('}',1)[0].rsplit('break;',1)[0]
    case_render = scope(gs, 'case queue::kGifAtlas: {').split('{',1)[1].rsplit('}',1)[0].rsplit('break;',1)[0]
    cpu = cpu.replace('else if(item.type==ps2::gs::queue::kGifScene)',
                      'else if(item.type==ps2::gs::queue::kGifAtlas){ using namespace ps2; '
                      'const ps2::gs::queue::Header h{item.type,unsigned(item.bytes.size()),item.arg0,item.arg1};'
                      'const auto *payload=item.bytes.data();if(vu){'+case_vu+'}else{'+case_render+'}}'
                      'else if(item.type==ps2::gs::queue::kGifScene)')
    fixture = Path(__file__).with_name('qmap_atlas_transport.inc').read_text().replace('// ACTUAL WRITER',wrap('writer',writer))
    fixture = fixture.replace('// ACTUAL ORIGINAL WRITER',wrap('writer_original',re.sub(
        r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',part(old,0x15c33c,0x15cad0))))
    payload = tmp_path/'source.bin'
    payload.write_bytes(image.read(0x992c78,32) + image.read(0x4f56e0,20) + image.read(0x4f4ffc,20))
    unit = tmp_path/'qmap.cpp'
    unit.write_text(cpu.replace('#include "gs/gs.hpp"','#include "gs/gs.hpp"\n#include "at1_qmap_atlas.hpp"')+'\n'+fixture)
    exe = tmp_path/'qmap'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-DPS2_GPU','-O1','-g',
                    '-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-I'+str(RT/'include'),'-I'+str(RT/'src'),'-I'+str(RT/'src/gs'),'-I'+str(ROOT/'native'),
                    str(unit),'-o',str(exe)],check=True,timeout=120)
    subprocess.run([str(exe),str(payload)],check=True,timeout=45)
