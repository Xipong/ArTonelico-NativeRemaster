#!/usr/bin/env python3
"""Bound no-game verification against real imported retail payload (Linux/Windows).

All compiler outputs are disposable agent-storage files. Only the compact JSON
receipt is retained. Windows uses the existing SDK and console interop, no UI.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

P = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--runtime', type=Path, required=True)
    ap.add_argument('--game-data', type=Path, required=True)
    ap.add_argument('--source', type=Path, required=True)
    ap.add_argument('--receipt', type=Path, required=True)
    ap.add_argument('--sdk-root', type=Path, default=Path('/home/xipong/agent-work-main/toolchains'))
    a = ap.parse_args()
    if 'AGENT_OUT_DIR' not in os.environ:
        ap.error('run through agent-storage')
    out = Path(os.environ['AGENT_OUT_DIR'])
    sources = [P / 'tests/test_game_data_native.cpp', P / 'native/at1_game_data_pak.cpp']
    includes = [P / 'native', a.runtime / 'runtime/include', a.runtime / 'host']
    bound = [*sources, P / 'native/at1_game_data_pak.hpp', a.runtime / 'runtime/src/disc.cpp',
             a.runtime / 'runtime/include/ps2/disc.hpp', a.runtime / 'host/game_data_boot.hpp',
             a.runtime / 'runtime/src/at1_game_data_pak.cpp', a.runtime / 'runtime/include/at1_game_data_pak.hpp',
             P / 'tools/build_game_data.py', Path(__file__).resolve()]
    disc = a.runtime / 'runtime/src/disc.cpp'
    if 'at1_game_data_layout.hpp' in disc.read_text():
        layout = disc.with_name('at1_game_data_layout.cpp')
        sources.append(layout)
        bound.extend([layout, a.runtime / 'runtime/include/at1_game_data_layout.hpp'])
    hashes = {str(p): sha(p) for p in bound}
    assert sha(P / 'native/at1_game_data_pak.cpp') == sha(a.runtime / 'runtime/src/at1_game_data_pak.cpp')
    assert sha(P / 'native/at1_game_data_pak.hpp') == sha(a.runtime / 'runtime/include/at1_game_data_pak.hpp')
    sources.append(disc)
    pack, boot = a.game_data / 'disc.at1pak', a.game_data / 'boot.elf'
    receipt = {'schema': 1, 'scope': 'NO GAME: production native reader, ISO9660 index, host bootstrap helper and CDVD sector API',
               'source_sha256': hashes, 'cases': [], 'commands': [], 'status': 'started',
               'not_verified': ['full native game build', 'gameplay', 'GPU', 'EE/VU engine performance']}

    def command(cmd, env=None, timeout=240):
        receipt['commands'].append(list(map(str, cmd)))
        r = subprocess.run(list(map(str, cmd)), env=env, capture_output=True, text=True, timeout=timeout)
        if r.returncode:
            raise RuntimeError(f'exit {r.returncode}: {r.stdout[-3000:]} {r.stderr[-3000:]}')
        return r

    try:
        compiler = a.sdk_root / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        exe = out / 'game-data-native'
        command(['g++', '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread',
                 *['-I' + str(p) for p in includes], *sources, '-o', exe])
        for mode, args in [('probe', [pack]), ('verify', [pack, a.source]), ('disc', [pack, boot]),
                           ('bootstrap', [pack, boot]), ('bootstrap', ['auto', boot])]:
            r = command([exe, mode, *args], timeout=420)
            receipt['cases'].append({'platform': 'linux', 'mode': mode, 'result': json.loads(r.stdout), 'diagnostic_tail': r.stderr[-1000:]})
        wexe = out / 'game-data-native.exe'
        env = os.environ.copy()
        env['TEMP'] = env['TMP'] = win(out)
        env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':') if s and s.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
        command([compiler, '-std=c++20', '-O2', '-g0', '-static', '-Wall', '-Wextra', '-Werror',
                 *['-I' + win(p) for p in includes], *[win(p) for p in sources], '-o', win(wexe)], env=env)
        wexe.chmod(0o700)
        for mode, args in [('probe', [win(pack)]), ('disc', [win(pack), win(boot)]),
                           ('bootstrap', [win(pack), win(boot)]), ('bootstrap', ['auto', win(boot)])]:
            r = command([wexe, mode, *args], env=env)
            receipt['cases'].append({'platform': 'windows', 'mode': mode, 'result': json.loads(r.stdout), 'diagnostic_tail': r.stderr[-1000:]})
        receipt['windows_compiler_sha256'] = sha(compiler)
        receipt['sources_stable'] = hashes == {str(p): sha(p) for p in bound}
        if not receipt['sources_stable']:
            raise RuntimeError('reader/bootstrap sources changed during verification')
        receipt['status'] = 'passed'
    except Exception as e:
        receipt['status'] = 'failed'
        receipt['error'] = str(e)
    with a.receipt.open('x', encoding='utf-8') as f:
        f.write(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps({k: receipt[k] for k in ['status', 'cases']} | ({'error': receipt['error']} if 'error' in receipt else {}), indent=2))
    return 0 if receipt['status'] == 'passed' else 1


if __name__ == '__main__':
    raise SystemExit(main())
