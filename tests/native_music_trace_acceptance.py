#!/usr/bin/env python3
"""Bounded passive music observe -> actual JSON consumer regression, CPU only.

Run via agent-storage; no full build/generated copy/ELF execution/audio decoding.
The fixture supplies controlled CPU/RAM at the already source-bound hook sites.
"""
from __future__ import annotations
import argparse
import ast
import hashlib
import json
import os
from pathlib import Path
import subprocess
import zipfile

P = Path(__file__).resolve().parents[1]
W = P.parents[1]
R = P / 'upstream/runtime'
MODES = ('flood', 'variants', 'clock', 'poll-pressure', 'reclaim', 'invalid', 'reset', 'disabled', 'max-json', 'dispatch')
POLL_PCS = {0x3A7A58, 0x3A7A74, 0x3A7DD8, 0x3A7E0C, 0x3A81A8, 0x3A81C4,
            0x3A9120, 0x3A913C, 0x3A93C0, 0x3A93DC}
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
JSON_BOUND = 4 * 1024 * 1024


def digest(data):
    return hashlib.sha256(data).hexdigest()


def select(trace, pc):
    return [e for e in trace['events'] if e['pc'] == pc]


def consume(mode, raw):
    t = json.loads(raw)
    es = t['events']
    # This is the original defect's RED assertion, before new metadata checks.
    if mode == 'flood':
        assert len(select(t, 0x1482D0)) == 2 and len(select(t, 0x3A7968)) == 1, \
            'poll prefix hid subsequent game play and CRI stop from JSON consumer'
    assert t['format'] == 'at1-cri-passive-v2' and t['elf_sha256'] == ELF_SHA
    assert t['capacity'] == 2048 and len(es) == t['retained'] <= 2048
    assert len(raw) <= JSON_BOUND
    ordinals = [e['ordinal'] for e in es]
    assert ordinals == sorted(set(ordinals)) and all(n < t['observed'] for n in ordinals)
    assert t['observed'] == len(es) + t['dropped']
    loss = t['loss']
    assert set(loss) == {'poll_coalesced', 'clock_sampled', 'poll_capacity_dropped',
                         'control_capacity_dropped', 'poll_evicted'}
    assert sum(loss.values()) == t['dropped'] and all(v >= 0 for v in loss.values())
    capture = t['capture']
    assert capture == {'policy': 'meaningful-polls-v1', 'poll_capacity': 512,
                       'clock_sample_every': 64, 'poll_state_capacity': 80}
    assert sum(e['pc'] in POLL_PCS for e in es) <= 512
    for e in es:
        clock = e['clock']
        assert clock['timeline_valid'] and clock['pipe_valid']
        assert clock['adma']['valid']
        if mode == 'max-json':
            assert clock['ee_ticks'] == clock['adma']['epoch'] == 2**64 - 1
            assert clock['adma']['accepted'] == [2**64 - 1] * 2
        else:
            assert clock['adma']['epoch'] == 2
            assert clock['adma']['accepted'] == [256,512] and clock['adma']['consumed'] == [32,32]
            assert clock['adma']['queued'] == [224,480] and clock['adma']['padding'] == [0,0]
            assert clock['adma']['sink_frames'] == 32
            assert clock['ee_ticks'] % 6144 == 0
            assert clock['accepted_frames'] - clock['played_frames'] == 200
            assert clock['played_frames'] - clock['source_position_frames'] == 100
            assert (clock['dropped_frames'], clock['silence_frames'], clock['dry_events']) == (7, 9, 3)
        assert len(e['registers_u32']) == 32
        assert len(e['time_outputs']) == 2
        handle = e['argument_handle']
        assert len(handle['raw_hex']) == (400 if handle['readable'] else 0)
    if mode == 'dispatch':
        # The guarded instrumentation owns the hook inventory independently
        # of the C++ observer. Every hooked PC must reach the public trace.
        source = ast.parse((P / 'tools/instrument_audio_units.py').read_text())
        hooks = next(ast.literal_eval(node.value) for node in source.body
                     if isinstance(node, ast.Assign) and any(
                         isinstance(target, ast.Name) and target.id == 'HOOKS' for target in node.targets))
        assert {e['pc'] for e in es} == set(hooks)
        assert t['observed'] == 2 * len(hooks) and t['dropped'] == len(POLL_PCS)
        assert loss['poll_coalesced'] == len(POLL_PCS)
        for pc in hooks:
            assert len(select(t, pc)) == (1 if pc in POLL_PCS else 2)
    elif mode == 'flood':
        expected = [0x1482D0] * 2
        for a, b in [(0x3A96B0, 0x3A96D8), (0x3A8770, 0x3A8798), (0x3A9428, 0x3A9450)]:
            expected += [a, b] * 2
        expected += [0x3A7968, 0x3A7984, 0x148348, 0x148628]
        assert [e['pc'] for e in es if e['pc'] not in POLL_PCS] == expected
        assert [e['registers_u32'][5] for e in select(t, 0x1482D0)] == [17, 18]
        assert [e['registers_u32'][5] for e in select(t, 0x3A96B0)] == [1, 0]
        assert [e['registers_u32'][5] for e in select(t, 0x3A8770)] == [128, 256]
        assert select(t, 0x1482D0)[0]['ordinal'] == 6000 * 2
        assert len(select(t, 0x3A7A58)) == len(select(t, 0x3A7A74)) == 2
        assert loss['poll_coalesced'] == (6000 - 1) * 2 and t['dropped'] == loss['poll_coalesced']
        # r4 was deliberately clobbered; r16 is the source wrapper's handle.
        for pc in (0x3A7984, 0x3A96D8, 0x3A8798, 0x3A9450, 0x3A7A74):
            assert all(e['argument_handle']['address'] == 0x20000 for e in select(t, pc))
    elif mode == 'variants':
        assert [e['registers_u32'][2] for e in select(t, 0x3A7A74)] == [0, 3, 5, 3, 3]
        assert [e['argument_handle']['address'] for e in select(t, 0x3A7A74)] == [0x20000] * 4 + [0x20100]
        assert [e['registers_u32'][5] for e in select(t, 0x3A7DD8)] == [0x120000, 0x120008, 0x120000]
        assert [e['registers_u32'][17] for e in select(t, 0x3A7E0C)] == [0x120000, 0x120008, 0x120000]
        assert [e['time_outputs'] for e in select(t, 0x3A7E0C)] == [[12345, 48000], [12346, 48000], [12347, 48000]]
        for pc in (0x3A913C, 0x3A93DC):
            assert [e['registers_u32'][2] for e in select(t, pc)] == [0, 1, 0]
        assert loss['clock_sampled'] == loss['poll_capacity_dropped'] == 0
    elif mode == 'clock':
        values = [0] + [i * 32 for i in range(64, 6000, 64)]
        assert [e['time_outputs'][0] for e in select(t, 0x3A7E0C)] == values + [32, 64, 999999, 1000000]
        assert [e['time_outputs'][1] for e in select(t, 0x3A7E0C)][-4:] == [48000, 44100, 48000, 48000]
        assert [e['registers_u32'][2] for e in select(t, 0x3A81C4)] == values + [4]
        assert loss['clock_sampled'] == 2 * (6000 - len(values))
        assert loss['poll_capacity_dropped'] == 0
    elif mode == 'poll-pressure':
        assert len(es) == 512 + 3 and t['observed'] == 3000 + 3
        assert loss['poll_capacity_dropped'] == 3000 - 512
        assert [e['pc'] for e in es[-3:]] == [0x1482D0, 0x3A7968, 0x3A7984]
        assert not loss['control_capacity_dropped']
    elif mode == 'reclaim':
        assert len(es) == 2048 and {e['pc'] for e in es} == {0x148628}
        assert [e['registers_u32'][5] for e in es] == list(range(2048))
        assert loss == {'poll_coalesced': 0, 'clock_sampled': 0, 'poll_capacity_dropped': 1,
                        'control_capacity_dropped': 1, 'poll_evicted': 512}
    elif mode == 'invalid':
        assert t['observed'] == 4 and len(es) == 4
        assert all(not e['argument_handle']['readable'] for e in es)
        assert es[1]['time_outputs'] == [None, None] and es[-1]['time_outputs'] == [None, None]
    elif mode == 'reset':
        assert t['observed'] == len(es) == 2 and t['dropped'] == 0
    elif mode == 'disabled':
        assert t['observed'] == len(es) == t['dropped'] == 0
    elif mode == 'max-json':
        assert len(es) == 2048 and t['dropped'] == 0
        assert all(e['budget'] == -(2**31) and e['cri_tick_raw'] == 2**32-1 for e in es)
    return {'observed': t['observed'], 'retained': len(es), 'dropped': t['dropped'],
            'loss': loss, 'json_bytes': len(raw), 'json_sha256': digest(raw),
            'pcs': {hex(pc): len(select(t, pc)) for pc in sorted({e['pc'] for e in es})}}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--only-clang', action='store_true', help='small RED/control run; final defaults also run UBSan')
    args = ap.parse_args()
    out = Path(os.environ['AGENT_OUT_DIR'])
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    report = {'scope': 'CPU-only actual observe and production JSON serializer; controlled hook CPU/RAM, no game/AOT/playback',
              'commands': [], 'results': {}}
    files = [P/'native/at1_native_music.cpp', P/'native/at1_native_music.hpp', Path(__file__),
             P/'tests/native_music_trace.cpp', R/'runtime/include/ps2/cpu.hpp', R/'runtime/include/ps2/memory.hpp']
    bound = {str(p.relative_to(W)): digest(p.read_bytes()) for p in files}
    report['bound_sources'] = bound
    def run(argv):
        p = subprocess.run([str(a) for a in argv], capture_output=True, timeout=120)
        report['commands'].append({'argv': [str(a) for a in argv], 'exit': p.returncode,
                                   'stdout_bytes': len(p.stdout), 'stdout_sha256': digest(p.stdout),
                                   'stderr_tail': p.stderr[-4000:].decode(errors='replace')})
        if p.returncode:
            raise AssertionError(f'command failed: {argv}\n{p.stderr.decode(errors="replace")}')
        return p.stdout
    try:
        compilers = [('clang', 'clang++', [])]
        if not args.only_clang:
            compilers += [('ubsan', 'g++', ['-fsanitize=undefined', '-fno-sanitize-recover=all'])]
        with zipfile.ZipFile(out/'captures.zip', 'x', compression=zipfile.ZIP_DEFLATED) as z:
            for label, compiler, extra in compilers:
                exe = obj / ('passive-' + label)
                run([compiler, '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', *extra,
                     '-I'+str(R/'runtime/include'), '-I'+str(P/'native'),
                     P/'tests/native_music_trace.cpp', P/'native/at1_native_music.cpp', '-o', exe])
                for mode in MODES:
                    raw = run([exe, mode])
                    z.writestr(f'{label}/{mode}.json', raw)
                    # Always retain a compact original-defect witness on RED.
                    report['last_capture'] = {'compiler': label, 'mode': mode,
                        'observed': json.loads(raw)['observed'],
                        'retained': len(json.loads(raw)['events']),
                        'game_play_entries': len(select(json.loads(raw), 0x1482D0)),
                        'stop_entries': len(select(json.loads(raw), 0x3A7968))}
                    report['results'][label+'/'+mode] = consume(mode, raw)
        if not args.only_clang:
            assert all(report['results']['clang/'+mode]['json_sha256'] ==
                       report['results']['ubsan/'+mode]['json_sha256'] for mode in MODES), 'compiler output drift'
            report['cross_compiler_json_byte_identical'] = True
        assert bound == {str(p.relative_to(W)): digest(p.read_bytes()) for p in files}, 'source drift during test'
        report['source_drift_checked'] = True
        report['status'] = 'passed'
    except BaseException as e:
        report['status'] = 'failed'
        report['error'] = repr(e)
        raise
    finally:
        (out/'evidence.json').write_text(json.dumps(report, indent=2)+'\n')
        print(json.dumps({'status': report['status'], 'cases_passed': len(report['results']),
                          'source_drift_checked': report.get('source_drift_checked', False),
                          'cross_compiler_json_byte_identical': report.get('cross_compiler_json_byte_identical', False),
                          'last_capture': report.get('last_capture'), 'error': report.get('error')}, indent=2))


if __name__ == '__main__':
    main()

