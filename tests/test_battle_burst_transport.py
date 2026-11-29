"""Run the pinned retail Burst type-5 writer through the production DMA/GIF path."""
from pathlib import Path
import json
import subprocess
import sys

from test_native_packet_transport import production_transport_source
from rendering.presentation.test_gpu_present_ack import scope

ROOT = Path(__file__).resolve().parents[1]
PRIVATE = ROOT.parents[1] / 'builds/ArTonelicoNative/private'
RT = ROOT / 'upstream/runtime/runtime'
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide
import instrument_battle_pointer_units as pointer


def test_retail_burst_type5_producer_to_gif(tmp_path):
    import pytest
    elf = PRIVATE / 'retail-files/SLPS_256.04'
    generated = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
    if not elf.is_file() or not generated.is_dir():
        pytest.skip('pinned Japanese retail ELF and generated input required')
    wide.elf_binding(elf)
    files = {name: (generated / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, True)
    writer = transformed['unit_0005.cpp'].decode()
    start, stop = (writer.index(f'L_{pc}:\n') for pc in ('00115A28', '00115CBC'))
    writer = writer[start:stop]
    assert writer.count('at1_battle_hud::record_burst_fill(c)') == 1
    invocation = wide.battle_burst_invocation((generated / 'unit_0033.cpp').read_bytes())
    assert invocation.count('at1_battle_hud::begin_burst_fills(c)') == 1
    assert invocation.count('at1_battle_hud::end_burst_fills(c)') == 1
    assert wide.composition_original('unit_0005.cpp', transformed['unit_0005.cpp'].decode()).encode() == files['unit_0005.cpp']
    assert pointer.observer_original(wide.BATTLE_BURST_OWNER,
        pointer.transform_unit(wide.BATTLE_BURST_OWNER, invocation)) == invocation
    with pytest.raises(ValueError):
        pointer.transform_unit(wide.BATTLE_BURST_OWNER, invocation + '\n')
    # Preserve the real entry/call/return blocks. The test stops before the
    # next unrelated battle draw; its original 2F5898 call invokes our slice.
    a = invocation.index('L_001CF408:\n')
    b = invocation.index('L_001CF414:\n', a)
    boundary = ''.join(invocation[b:].splitlines(keepends=True)[:2])
    body = invocation[a:b] + '    goto L_001CF414;\n' + boundary + '    return;\n'
    def slice_writer(name, unit, start, stop):
        src = transformed[unit].decode()
        a, b = (src.index(f'L_{pc}:\n') for pc in (start,stop))
        return f'void {name}(Cpu &c,unsigned depth) {{ goto L_{start};\n' + src[a:b] + '}\n'
    assert wide.composition_original('unit_0003.cpp', transformed['unit_0003.cpp'].decode()).encode() == files['unit_0003.cpp']
    (tmp_path / 'burst_writer.inc').write_text(
        'void burst_writer(Cpu &c,unsigned depth) { goto L_00115A28;\n' + writer + '}\n'
        'void burst_invocation(Cpu &c,unsigned depth) { goto L_001CF408;\n' + body + '}\n' +
        slice_writer('quad_writer','unit_0005.cpp','001147E8','00114A28') +
        slice_writer('stretch_writer','unit_0005.cpp','00114CCC','00114F44') +
        slice_writer('bar_writer','unit_0003.cpp','0010F6A4','0010F7E0'))
    transport = production_transport_source().replace('pair,portrait;','pair,portrait,battle;').replace(
        'witness(at1::hud_packets::active_portrait)}',
        'witness(at1::hud_packets::active_portrait),witness(at1::hud_packets::active_scene_party)}')
    (tmp_path / 'native_packet_transport_runtime.hpp').write_text(transport)
    gs, hw, gpu = ((RT / name).read_text() for name in ('src/gs/gs.hpp','src/gs/gpu/hwdraw.hpp','src/gs/gpu/gpu.cpp'))
    (tmp_path / 'burst_scene_ingress.inc').write_text('namespace battle_scene_test {\n' +
        scope(gs, 'struct Vertex {') + ';\nnamespace hw {\n' + '\n'.join(
            scope(hw, f'struct {name} {{') + ';' for name in ('ScenePartyTicket','ScenePartyPart','ScenePartySprite')) +
        '\n}\n' + scope(gpu, 'static std::optional<hw::ScenePartySprite> scene_party_sprite(') + '\n}\n')
    trace = ROOT.parents[1] / ('logs/agent-runs/at1-caption-live-exact-battle-registers-0b801b1dbc514953b82cdd2b5d1c5660/'
                              'kept/out/native.log')
    if not trace.is_file():
        pytest.skip('retained Japanese retail trace 31660 required')
    with trace.open() as inp:
        events = [json.loads(line.removeprefix('[gs-raw] ')) for line in inp if line.startswith('[gs-raw] ')]
    draws = {e['primitive']: e for e in events if e['render_frame']==31660}
    pack = lambda words: sum(x << (16*i) for i,x in enumerate(words))
    with (tmp_path / 'burst-source.txt').open('w') as out:
        for i in (446, 447):
            event = draws[i]
            assert event['attr'] == 342
            vx = event['vertices']
            fields = [event['tex0'], *[n for v in vx for n in (pack(v['uv']), pack(v['xyz']))]]
            print(*fields, file=out)
        # One standard two-stripe HP bar and one MP bar with both edge
        # stripes. UV is inherited from the preceding draw, not in type 42.
        for i in (518, 519, 531, 532, 533, 534):
            event = draws[i]
            a, b = event['vertices']
            assert event['attr'] == 70 and event['alpha'] & 255 == 0x48 and a['rgba'] == b['rgba']
            print(int.from_bytes(bytes(a['rgba']), 'little'), pack(a['xyz']), pack(b['xyz']), file=out)
    binary = tmp_path / 'battle-burst-transport'
    build = subprocess.run([
        'g++', '-std=c++20', '-DPS2_GPU', '-O1', '-g', '-mavx2', '-ffunction-sections', '-Wl,--gc-sections',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(tmp_path), '-I' + str(RT.parent / 'engine/include'), '-I' + str(RT / 'include'), '-I' + str(ROOT/'native'), '-I' + str(RT / 'src'),
        str(ROOT / 'tests/battle_burst_transport.cpp'), '-o', str(binary)
    ], capture_output=True, text=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary, elf, tmp_path / 'burst-source.txt'], capture_output=True, text=True, timeout=25)
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'BURST TYPE5 TRANSPORT PASS' in run.stdout
