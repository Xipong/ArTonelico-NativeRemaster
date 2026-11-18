#!/usr/bin/env python3
"""Run the real native host's layout admission path with a synthetic ELF.

No original game data, graphics, or gameplay. A valid layout reaches the
unchanged retail ELF pin, which must refuse the otherwise-loadable fixture.
"""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run(command, expected=0, **kwargs):
    result = subprocess.run(list(map(str, command)), text=True, encoding='utf-8', errors='replace',
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=180, **kwargs)
    if result.returncode != expected:
        raise RuntimeError(f'{command} exited {result.returncode}, wanted {expected}:\n{result.stdout[-8000:]}')
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--recompiler', type=Path, required=True)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--cxx', default='clang++')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='layout boot test ') as temporary:
        work = Path(temporary)
        guest_elf = work / 'GAME.ELF'
        code = [0x1000ffff, 0]  # simple waiting loop; it must never run
        data = bytearray(0x100 + 4 * len(code))
        data[:7] = b'\x7fELF\x01\x01\x01'
        struct.pack_into('<HHIIIIIHHHHHH', data, 16, 2, 8, 1, 0x100000, 52, 0, 0, 52, 32, 1, 40, 0, 0)
        struct.pack_into('<8I', data, 52, 1, 0x100, 0x100000, 0, 4 * len(code), 4 * len(code), 5, 4)
        struct.pack_into('<2I', data, 0x100, *code)
        guest_elf.write_bytes(data)
        iso = work / 'disc image.iso'
        run([sys.executable, ROOT / 'scripts/mkiso.py', iso, guest_elf])
        image = iso.read_bytes()
        payload = work / 'game data ü'
        payload.mkdir()
        elf = payload / 'boot.elf'
        layout = payload / 'disc.at1layout'
        sector = 2048
        cnf = b'BOOT2 = cdrom0:\\SLPS_256.04;1\r\n'
        # Named component admission must not require a PVD or ISO directory.
        files = [('_disc/gap-0.bin', bytes(20 * sector)), ('system/SYSTEM.CNF', cnf),
                 ('_disc/gap-1.bin', bytes(sector - len(cnf))), ('boot.elf', data),
                 ('_disc/gap-2.bin', bytes(sector - len(data))), ('assets/RPK.BIN', bytes(sector))]
        logical = b''.join(part for _, part in files)
        rows = [f'AT1LAY01\n{len(logical)}\t{hashlib.sha256(logical).hexdigest()}\n']
        at = 0
        for name, part in files:
            path = payload / name
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(part)
            rows.append(f'{at}\t{len(part)}\t{hashlib.sha256(part).hexdigest()}\t{name}\n')
            at += len(part)
        layout.write_bytes(''.join(rows).encode('ascii'))
        generated = work / 'generated'
        run([args.recompiler.resolve(), guest_elf, '--out', generated])
        build = work / 'build'
        run(['cmake', '-S', ROOT, '-B', build, '-DCMAKE_BUILD_TYPE=Release',
             f'-DCMAKE_CXX_COMPILER={args.cxx}', f'-DPS2_GENERATED={generated}',
             f'-DPS2_RUNTIME_LIB={args.runtime.resolve()}'])
        run(['cmake', '--build', build, '--parallel', '2', '--target', 'ps2run'])
        exe = build / ('ps2run.exe' if os.name == 'nt' else 'ps2run')
        cwd = work / 'empty run folder'
        cwd.mkdir()
        env = {key: val for key, val in os.environ.items() if not key.startswith('PS2_')}
        env.update(PS2_GS='cpu', PS2_VU_LIVE='0', PS2_EE_LIVE='0')

        for opts in [[], ['--disc', layout]]:
            mounted = run([exe, elf, *opts], expected=2, cwd=cwd, env=env)
            assert '[at1-pointer] actual boot ELF binding failed' in mounted, mounted
            assert '[game-data]' not in mounted, mounted
        card = work / 'should not be created.ps2'
        bad_layout = work / 'renamed.at1layout'
        bad_layout.write_bytes(image)
        for unsupported in [iso, bad_layout, work / 'missing.at1layout']:
            refused = run([exe, elf, '--disc', unsupported, '--memcard', card], expected=1, cwd=cwd, env=env)
            assert '[game-data] cannot mount' in refused and '[at1-pointer]' not in refused, refused
        disc_only = run([exe, '--disc', layout], expected=2, cwd=cwd, env=env)
        assert 'usage: ps2run boot.elf' in disc_only and '[disc]' not in disc_only, disc_only
        assert not card.exists() and not list(cwd.iterdir()), 'refusal wrote guest state'
    print('Native layout boot: explicit and auto admission, retail identity refusal, and legacy input refusal passed')


if __name__ == '__main__':
    main()
