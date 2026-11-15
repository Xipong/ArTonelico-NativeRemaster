#!/usr/bin/env python3
"""Build a game-specific AOT executable in agent-storage, without modifying upstream.

Run through scripts/agent-storage run. Original/generated game code stays private.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(4 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--destination', type=Path, required=True)
    parser.add_argument('--generated', type=Path, required=True)
    parser.add_argument('--entries', type=Path)
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--build-type', default='Release', choices=['Release', 'RelWithDebInfo', 'Debug'])
    parser.add_argument('--compiler', default=shutil.which('clang++'))
    args = parser.parse_args()
    if not os.environ.get('AGENT_OBJ_DIR'):
        parser.error('run this command through scripts/agent-storage run')
    runtime = args.runtime.resolve(strict=True)
    elf = args.elf.resolve(strict=True)
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    if not args.compiler:
        parser.error('clang++ is required')
    if elf.read_bytes()[:7] != b'\x7fELF\x01\x01\x01':
        parser.error('expected a little-endian ELF32 input')
    destination = args.destination.resolve()
    if destination.exists():
        parser.error('destination already exists; preserve earlier builds and choose a new revision')
    generated = args.generated.resolve()
    if generated.exists() and any(generated.iterdir()):
        parser.error('generated folder is not empty; do not overwrite a prior source-bound translation')
    generated.mkdir(parents=True, exist_ok=True)
    build = Path(os.environ['AGENT_OBJ_DIR']) / 'native-linux'
    out = Path(os.environ['AGENT_OUT_DIR'])
    out.mkdir(parents=True, exist_ok=True)
    log = out / 'build.log'
    started = time.time()
    revision = subprocess.check_output(['git', '-C', str(runtime), 'rev-parse', 'HEAD'], text=True).strip()
    if subprocess.check_output(['git', '-C', str(runtime), 'status', '--porcelain'], text=True).strip():
        parser.error('upstream source is dirty; use a clean pinned runtime revision')
    elf_hash = sha256(elf)
    receipt = {'runtime_revision': revision, 'elf': str(elf), 'elf_sha256': elf_hash,
               'compiler': args.compiler, 'build_type': args.build_type, 'jobs': args.jobs,
               'generated': str(generated), 'commands': [], 'status': 'started'}

    def run(command: list[str]) -> None:
        print('+', ' '.join(command), flush=True)
        receipt['commands'].append(command)
        with log.open('ab') as stream:
            stream.write(('\n+ ' + ' '.join(command) + '\n').encode())
            result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=False)
        if result.returncode:
            lines = log.read_text(errors='replace').splitlines()
            print('\n'.join(lines[-55:]), flush=True)
            raise subprocess.CalledProcessError(result.returncode, command)

    configure = ['cmake', '-S', str(runtime), '-B', str(build), '-G', 'Unix Makefiles',
                 f'-DCMAKE_BUILD_TYPE={args.build_type}', f'-DCMAKE_CXX_COMPILER={args.compiler}',
                 '-DCMAKE_CXX_FLAGS=-ffp-contract=off', '-DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON']
    try:
        run(configure)
        run(['cmake', '--build', str(build), '--parallel', str(args.jobs), '--target', 'eerecomp', 'vurecomp'])
        command = [str(build / 'eerecomp'), str(elf), '--out', str(generated)]
        if args.entries:
            command += ['--entries', str(args.entries.resolve(strict=True))]
        run(command)
        run(configure + [f'-DPS2_GENERATED={generated}'])
        run(['cmake', '--build', str(build), '--parallel', str(args.jobs), '--target', 'ps2run'])
        if sha256(elf) != elf_hash:
            raise RuntimeError('ELF input changed during build')
        destination.mkdir(parents=True)
        for name in ['ps2run', 'eerecomp', 'vurecomp', 'libps2runtime.a']:
            shutil.copy2(build / name, destination / name)
        receipt['status'] = 'built'
        receipt['binaries'] = {name: sha256(destination / name) for name in ['ps2run', 'eerecomp', 'vurecomp', 'libps2runtime.a']}
        receipt['generated_files'] = len(list(generated.glob('*.cpp')))
        print('Native executable:', destination / 'ps2run', flush=True)
    except Exception as error:
        receipt['status'] = 'failed'
        receipt['error'] = str(error)
        raise
    finally:
        receipt['elapsed_seconds'] = round(time.time() - started, 3)
        (out / 'build-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
        if destination.exists():
            shutil.copy2(out / 'build-receipt.json', destination / 'build-receipt.json')

    return 0


if __name__ == '__main__':
    raise SystemExit(main())
