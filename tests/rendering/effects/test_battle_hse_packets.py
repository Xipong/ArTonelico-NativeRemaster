"""Opt-in first-battle producer witness using retained controller-route RAM (no state load)."""
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import zipfile

import pytest
import test_native_battle_target_pointer as retail
from test_native_battle_pointer import HARNESS, part, wrap
from rendering.presentation.test_gpu_present_ack import scope
from native_state_layout import RAM_SIZE, SCRATCHPAD_SIZE, read_layout

P = retail.P
LOGS = Path(os.environ.get('AT1_RETAINED_RUNS', P.parents[1] / 'logs/agent-runs'))
ATTACK = 'at-v16e-controller-attack-8910e5584a964bd8a9132d66745ba27b'
TRACE = 'at-battle-packet-domain-a27e92cf906840549617b4efeb106540'
FRAMES = (28000, 28204)
SITES = {0x12820c, 0x1285c0}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def open_capture(run, name, digest):
    path = LOGS / run / 'kept/out' / name
    if not path.is_file():
        pytest.skip(f'private retained input missing: {name}; not a native PASS')
    with path.open('rb') as source:
        assert hashlib.file_digest(source, 'sha256').hexdigest() == digest
    return zipfile.ZipFile(path)


def retained_inputs(obj):
    with open_capture(ATTACK, 'controller-evidence.zip',
                      'f985b103364c3d4f924e85b0b7ace327a9cf41d7a46d17f8171974457e1b6637') as attack:
        log = attack.read('native.log').decode()
        assert re.findall(r'\[watch\] frame 28200: write (\S+) = (\S+).*?ra (\S+)', log) == [
            ('015FEC28', '00000000', '0x001D1584'), ('015FEC38', '00000001', '0x001D1584')]
        for frame in FRAMES:
            name, = [n for n in attack.namelist() if n.endswith(f'_f{frame:06}/report.state')]
            with attack.open(name) as source:
                layout = read_layout(source)
                assert layout.version == 11 and layout.frame == frame
                source.seek(layout.ram_offset)
                ram_spr = source.read(RAM_SIZE + SCRATCHPAD_SIZE)
                assert len(ram_spr) == RAM_SIZE + SCRATCHPAD_SIZE
            (obj/f'{frame}.bin').write_bytes(ram_spr)
    with open_capture(TRACE, 'battle-packet-evidence.zip',
                      'c91f6fc0cf4a67de76e2797785297362457c979d252de5344b0c74107d464ff8') as trace:
        rows = [json.loads(line) for line in trace.read('art.jsonl').splitlines()]
        assert rows[0]['format'] == 'AT1_ART_TRACE01' and rows[-1]['reason'] == 'session_end'
        assert rows[-1]['records'] == len(rows)-2
        visible = [r for r in rows[1:-1] if r['ee_frame'] == 28000 and r['sprite'] == 0x1611c40 + 28080
                   and r['saved_returns'] == [0x127ab0, 0x1db93c, 0x1d582c] and r['projected_matches']]
        assert [r['part_ordinal'] for r in visible] == list(range(19))
        assert all(r['writer'] == 0xade9c0 and 0x70000000 <= r['packet'] < 0x70004000
                   and r['packet_bytes'] == 176 for r in visible)
        return visible


def original_producer():
    import instrument_scene_units as scenes
    import instrument_authored_effect_units as effects
    import instrument_widescreen_units as wide

    units = {name: (retail.G/name).read_text() for name in
             ['unit_0009.cpp', 'unit_000A.cpp', 'unit_000B.cpp', 'unit_0035.cpp', 'unit_0036.cpp',
              'unit_00B2.cpp', 'unit_00B3.cpp']}
    hashes = {name: sha(text.encode()) for name, text in units.items()}
    extra_pins = {'unit_0009.cpp': '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818',
                  'unit_00B2.cpp': '7be5e4f0af48c0b6ef4662fd2a19899558e6ca45e598233737b358910fafe67e',
                  'unit_00B3.cpp': '8f37e86dfe21f70054cca053e59cf824c8a0eb4465d092b60b13e12c987451c8'}
    for name, digest in hashes.items():
        assert digest == extra_pins.get(name, retail.ins.UNIT_SHA256.get(name))
    for name in ('unit_000A.cpp', 'unit_000B.cpp', 'unit_0035.cpp', 'unit_0036.cpp'):
        transformed = retail.ins.transform_unit(name, units[name])
        assert retail.ins.observer_original(name, transformed) == units[name]
        units[name] = transformed
    name = 'unit_000A.cpp'
    wide_source = wide.visibility_transform((retail.G/name).read_text(), name)
    wide_battle = retail.ins.transform_unit(name, wide_source)
    assert scenes.inverse_sprite_capture(scenes.instrument_sprite_capture(wide_battle, name)) == wide_battle
    with pytest.raises(ValueError):
        scenes.instrument_sprite_capture(wide_battle.replace('Seam::hse_reserve_a', 'Seam::hse_reserve_b'), name)
    u9, ua, ub, u35, u36, ub2, ub3 = units.values()
    ua = scenes.instrument_sprite_capture(ua, name)
    effects.authenticate_projected_hse('unit_0009.cpp', u9)
    effects.authenticate_projected_hse(name, ua)
    body = effects.instrument_battle_body('unit_0009.cpp', u9)
    sprite = body[body.index('L_00127ABC:'):body.index('\n}\n\n}', body.index('L_00127ABC:'))]
    sprite += '\n' + part(effects.instrument_battle_body(name, ua), 0x128000, 0x1287d8)
    # Join only exact cross-unit edges inside this producer, including its part loop.
    edges = {('000A', 1): 0x128000, ('000A', 4): 0x128080, ('000A', 14): 0x12832c,
             ('000A', 25): 0x128724, ('000A', 26): 0x128728, ('000A', 27): 0x128740,
             ('0009', 205): 0x127ca4}
    def join_edge(match):
        label = edges.get((match[1], int(match[2])))
        return (f'goto L_{label:08X};' if label is not None else
                f'throw std::runtime_error("foreign sprite edge {match[1]}:{match[2]}");')

    sprite = re.sub(r'\[\[clang::musttail\]\] return unit_([0-9A-F]+)\(c, (\d+)u, depth\);', join_edge, sprite)
    for pc, seam in retail.ins.SITES['unit_000A.cpp']:
        anchor = f'L_{pc:08X}:\n'
        if pc == 0x128728:
            anchor += '    ps2::at1_scene_capture::sprite_end(c);\n'
        assert sprite.count(anchor + f'    {retail.ins.SESSION}::notify(c, {retail.ins.SESSION}::Seam::{seam});\n') == 1
    spans = {'retail_thunk': part(ub, 0x12fe80, 0x12fe9c),
             'actor_draw': part(u35, 0x1d573c, 0x1d59e8),
             'body_draw': part(u36, 0x1db800, 0x1db958),
             'sprite_gate': part(u9, 0x127a88, 0x127abc),
             'sprite_draw': sprite,
             'project': part(ua, 0x128f2c, 0x12903c),
             'sin_source': part(ub2, 0x3cae98, 0x3caf48),
             'cos_source': part(ub2, 0x3caf60, 0x3cb018),
             'abs_source': part(ub2, 0x3caf48, 0x3caf60),
             'reduce_source': part(ub3, 0x3cdec0, 0x3ce1a0),
             'sin_kernel': part(ub3, 0x3cf198, 0x3cf2e8),
             'cos_kernel': part(ub3, 0x3cfb08, 0x3cfc00)}
    # Reuse the existing fixture's original memory/COP2 helpers, not its
    # fabricated descriptors, matrices, battle addresses or target-selector.
    prefix = HARNESS[:HARNESS.index('namespace bp=')]
    resume = {'retail_thunk': (0x12fe90,), 'actor_draw': (0x1d582c,), 'body_draw': (0x1db93c,),
              'sprite_gate': (0x127ab0,), 'sprite_draw': (0x127efc, 0x128200, 0x1285b4)}
    def resumable(name, body):
        for pc in resume.get(name, ()):
            label = f'L_{pc:08X}'
            assert f'{label}:' in body, label
            body = f'if (entry == 0x{pc:X}) goto {label};\n' + body
        return wrap(name, body)
    return prefix, ''.join(resumable(name, body) for name, body in spans.items()), hashes


def descriptor_hash(data):
    h = 2166136261
    for byte in data:
        h = ((h ^ byte) * 16777619) & 0xffffffff
    return h


def test_retained_first_battle_producer(tmp_path):
    if not retail.ELF.is_file() or not retail.G.is_dir():
        pytest.skip('private exact retail ELF/AOT unavailable; not a native PASS')
    cxx = shutil.which('g++')
    if not cxx:
        return pytest.skip('GCC unavailable')
    elf = retail.ins.elf_binding(retail.ELF)
    visible = retained_inputs(tmp_path)
    prefix, producer, hashes = original_producer()
    source = tmp_path/'retail.cpp'
    harness = (P/'tests/rendering/effects/battle_hse_packets_cpu.inc').read_text()
    host = (P/'upstream/runtime/host/main.cpp').read_text()
    marker = '[](ps2::Cpu &c, ps2::at1_battle_pointer::Seam seam) {'
    assert host.count(marker) == 1 and host.index(marker) > host.index('ps2::at1_battle_pointer::set_hooks({')
    dispatch = scope(host, marker)
    dma = scope((P/'upstream/runtime/runtime/src/dmac.cpp').read_text(), 'void deliver(int ch,')
    preempt = scope((P/'upstream/runtime/runtime/src/system.cpp').read_text(), 'bool preempt(Cpu &c)')
    source.write_text(prefix + harness.replace('// ORIGINAL PRODUCER', producer)
                      .replace('/* PRODUCTION DISPATCH */', dispatch).replace('/* PRODUCTION DMA */', dma)
                      .replace('/* PRODUCTION PREEMPT */', preempt))
    binary = tmp_path/'retail'
    runtime = P/'upstream/runtime/runtime/include'
    assert not (runtime/'at1_scene_capture.hpp').exists()
    subprocess.run([cxx, '-std=c++20', '-O1', '-mavx2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
                    '-Wno-unused-parameter', '-Wno-misleading-indentation', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(runtime), '-I'+str(P/'upstream/runtime/engine/include'), '-I'+str(P/'native'),
                    '-I'+str(P/'tests'), '-I'+str(Path(__file__).parent), source, P/'native/at1_battle_pointer.cpp',
                    P/'upstream/runtime/engine/effect_projection.cpp', '-o', binary], check=True, timeout=90)
    exe = subprocess.run([binary, *(str(tmp_path/f'{frame}.bin') for frame in FRAMES), tmp_path],
                         capture_output=True, text=True, timeout=45)
    assert exe.returncode == 0, exe.stderr + exe.stdout
    rows = [json.loads(line) for line in exe.stdout.splitlines()]
    pre, post = ([r for r in rows if r['frame'] == frame] for frame in FRAMES)
    assert [r['ordinal'] for r in pre] == [r['part_ordinal'] for r in visible]
    assert [r['part'] for r in pre] == [r['part'] for r in visible]
    assert [r['descriptor'] for r in pre] == [descriptor_hash(bytes.fromhex(r['part_hex'])) for r in visible]
    assert pre and post and pre[0]['cel'] != post[0]['cel']
    assert [len(pre), len(post)] == [19, 16]
    observed_sites = Counter(hex(r['site']) for r in rows)
    assert {int(site, 16) for site in observed_sites} == SITES
    for frame, expected in zip(FRAMES, (pre, post)):
        n = len(expected)
        for case, joined, emitted in (
            ('off', 0, 0), ('foreign', 0, 0), ('matched', n, n), ('unmatched', n-1, n),
            ('tail-aba', n-1, n), ('short', 0, n), ('interleaved-dma', 0, n),
            ('reset', 0, n), ('frame', 0, n), ('unwind', 0, n),
            ('bad-tag', 0, n-1), ('bad-xyz', 0, n-1), ('producer-aba', 0, n-1),
        ):
            scene = json.loads((tmp_path/f'{frame}-{case}.json').read_text())
            data = scene['battle_hse']
            assert not scene['interpolation_enabled'] and not scene['replay_enabled']
            assert scene['dma_provenance']['sealed'] == 0
            assert not data['gif_identity_proven'] and not data['gpu_identity_proven']
            assert (data['observed'], data['dma_joined'], len(data['packets'])) == (emitted, joined, emitted)
            if not emitted:
                continue
            assert [(p['ordinal'], p['part'], p['cel'], p['writer_pc']) for p in data['packets']] == [
                (p['ordinal'], p['part'], p['cel'], p['site']) for p in expected[n-emitted:]]
            bank = 8192 if frame == 28000 else 0
            end = max(p['scratch_offset']+176 for p in data['packets'])
            for i, p in enumerate(data['packets']):
                assert p['source_frame'] == frame and p['scratch_epoch'] > 0
                assert len(bytes.fromhex(p['packet'])) == 176 and len(bytes.fromhex(p['projected'])) == 64
                if case == 'matched' or (case in ('unmatched', 'tail-aba') and i):
                    assert p['dma'] == dict(sequence=1, address=0x80000000+bank, qwc=(end-bank)//16,
                                            offset=p['scratch_offset']-bank)
                else:
                    assert p['dma'] is None
    receipt = dict(scope='retail AOT and native world draw with controlled material and GIF services',
                   elf=elf, units=hashes, observation_sha256=sha((P/'native/at1_scene_capture.hpp').read_bytes()),
                   fixture_sha256=sha(harness.encode()), test_sha256=sha(Path(__file__).read_bytes()),
                   pre_frame=FRAMES[0], post_frame=FRAMES[1], actual_commit_frame=28200,
                   packet_counts=[len(pre),len(post)], cel=[pre[0]['cel'],post[0]['cel']], writer_sites=observed_sites,
                   separate_visible_trace_descriptor_matches=len(pre), guest_state_parity=True,
                   foreign_caller_rejected=True, tag_and_projection_rejected=True,
                   native_strip_counts=[len(pre), len(post)], native_rectangle_counts=[0, 3],
                   native_source_equals_original_projection=True, deferred_refusal_preserves_original_output=True,
                   interleaved_same_bytes_rejected=True, post_tail_reuse_revokes_scratch_witness=True,
                   dma_counts=[len(pre), len(post)], controlled_dma_matching=True, terminal_short_reset_frame_unwind=True,
                   unmatched_and_interleaved_same_bytes_refused=True, interleaved_dma_mode_refused=True,
                   production_dispatch_sha256=sha(dispatch.encode()), production_dma_sha256=sha(dma.encode()),
                   references=[ATTACK, TRACE])
    if 'AGENT_OUT_DIR' in os.environ:
        (Path(os.environ['AGENT_OUT_DIR'])/'battle-hse-live-aot.json').write_text(json.dumps(receipt, indent=2)+'\n')
