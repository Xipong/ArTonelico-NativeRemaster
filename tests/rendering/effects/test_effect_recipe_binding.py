"""Retail author JAL -> packet-free mode 17 binding on retained source state."""
import os
from pathlib import Path
from struct import pack, unpack_from
import subprocess

import pytest
from rendering.effects.test_effect_hse_source import ROOT, capture, extract_hse_effect_sources
from native_state_layout import RAM_SIZE, read_layout
from instrument_effect_source_units import authenticate_elf, transform_unit


def test_retail_mode17_before_author(tmp_path):
    elf, units = (os.getenv(name) for name in ('AT1_ELF', 'AT1_SYSTEM_MENU_GENERATED'))
    if not elf or not units:
        pytest.skip('requires pinned JP ELF and generated units')
        return
    authenticate_elf(Path(elf).read_bytes())
    _, animation, _, _, _, tim = extract_hse_effect_sources(tmp_path)
    logs = Path(os.environ['AT1_RETAINED_RUNS'])
    with capture(logs, 'at-v16g-campaign-continue-6e28cb67c83b4db6a3a14bf195278c43',
                 'campaign-evidence.zip', 'd3ef1ed7d91c539932f92dae10231648cb949ea4d841e64e78a7dcec8ddbdbf9') as z:
        member, = [n for n in z.namelist() if n.endswith('f032000/report.state')]
        with z.open(member) as source:
            layout = read_layout(source)
            assert layout.frame == 32000
            source.seek(layout.cpu_offset)
            cpu = source.read(layout.ram_offset-layout.cpu_offset)
            ram = source.read(RAM_SIZE)
        flat, = [n for n in z.namelist() if n.endswith('f028000/report.state')]
        with z.open(flat) as source:
            layout = read_layout(source)
            assert layout.frame == 28000
            source.seek(layout.cpu_offset)
            flat_cpu = source.read(layout.ram_offset-layout.cpu_offset)
    u32 = lambda address: unpack_from('<I', ram, address)[0]
    sprite = u32(0x863dd0)+0xdfee0+28080
    table = u32(sprite+8)
    registry = 0xc265e0
    slot, = [addr for addr in range(registry, registry+32*20, 20) if u32(addr+4)==table]
    arena, allocations, count = unpack_from('<IIH', ram, slot+8)
    hse = u32(allocations+4*4)
    blob = animation.read_bytes()
    assert ram[hse:hse+len(blob)] == blob
    assert u32(table+4*20+4)==hse+12
    gp = unpack_from('<I', cpu, 28*16)[0]
    # The recorded 32000 state is NOT the mode-17 call at live frame 34836.
    # Carry its actual relocation/actor/VF data and a second real camera from
    # 28000. Replay the later call's phase/alpha/flags with a controlled owner.
    chunks = (
        (sprite,160), (registry,32*20), (table,count*20), (arena,count*648),
        (allocations,count*4), (hse,len(blob)), (gp-26616,18),
    )
    fixture = tmp_path/'state-chunks.bin'
    with fixture.open('wb') as out:
        out.write(pack('<III',sprite,gp,len(chunks)))
        out.write(cpu)
        out.write(flat_cpu)
        for address,size in chunks:
            assert 0<address<RAM_SIZE and 0<size<=RAM_SIZE-address
            out.write(pack('<II',address,size))
            out.write(ram[address:address+size])

    text = transform_unit('unit_001F.cpp', (Path(units)/'unit_001F.cpp').read_bytes()).decode('ascii')
    assert 'case 196u: goto L_0017F23C;' in text
    entry = text[text.index('\nL_0017F23C:'):text.index('\nL_0017F24C:')]
    assert 'ps2::at1_effect_author::wave_begin(c);' in entry
    assert 'c.pc = 0x0017E5F0u; return;' in entry
    (tmp_path/'effect_binding_site.inc').write_text(entry, encoding='ascii')
    rt = ROOT/'upstream/runtime'
    exe = tmp_path/'effect_recipe_binding'
    subprocess.run([os.environ.get('AT1_EFFECT_TRACE_CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra',
                    '-Werror', '-Wno-unused-label', '-ffp-contract=off', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I', rt/'runtime/include', '-I', ROOT/'native', '-I', rt/'engine/include', '-I', tmp_path,
                    ROOT/'tests/rendering/effects/effect_recipe_binding_cpu.cpp', rt/'engine/effect_projection.cpp',
                    rt/'runtime/src/at1_native_effect_assets.cpp', '-o', exe], check=True, timeout=90)
    subprocess.run([exe, fixture, tim], check=True, timeout=20)
