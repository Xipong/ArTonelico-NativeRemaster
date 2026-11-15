#!/usr/bin/env python3
"""Build only the pinned standalone GS DLL using the approved portable MSVC kit.

Run through agent-storage. This does not build Fixer's game runtime, modify the
native EE runtime, install drivers, or launch a window.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

PIN = 'c5a71482dd99f1351bd1ac9d9549098645ddf12c'
WORKSPACE = Path('/home/xipong/agent-work-main')


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(4 << 20), b''):
            h.update(block)
    return h.hexdigest()


def winpath(path: Path) -> str:
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip().replace('\\', '/')


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=WORKSPACE / 'toolchains/ps2-gs-fixer')
    parser.add_argument('--msvc-root', type=Path, default=Path('/mnt/c/BuildTools'))
    parser.add_argument('--destination', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--source-binding', type=Path, help='exact reviewed private GS extension binding')
    args = parser.parse_args()
    if not os.environ.get('AGENT_OBJ_DIR'):
        parser.error('run through agent-storage')
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    source = args.source.resolve(strict=True)
    destination = args.destination.resolve()
    if destination.exists():
        parser.error('refusing to overwrite a previous GS build')
    revision = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if revision != PIN:
        parser.error('expected the pinned standalone GS base')
    spec = importlib.util.spec_from_file_location('_at1_windows_helpers', Path(__file__).with_name('build_windows.py'))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    try:
        identity = helper.source_identity(source, args.source_binding)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    gs = source / 'third_party/src/pcsx2gs/pcsx2-gs'
    sdk = args.msvc_root.resolve(strict=True)
    setup = sdk / 'setup_x64.bat'
    cmake = WORKSPACE / 'toolchains/cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe'
    ninja = WORKSPACE / 'toolchains/ninja-windows/ninja.exe'
    for path in [setup, cmake, ninja, gs / 'include/pcsx2gs_api.h']:
        if not path.is_file():
            parser.error('missing input: ' + str(path))
    obj = Path(os.environ['AGENT_OBJ_DIR']) / 'gs'
    obj.mkdir()
    out = Path(os.environ['AGENT_OUT_DIR'])
    log = out / 'build.log'
    started = time.time()
    receipt = {'source_repository': 'https://github.com/w1284603830/PS2Recomp-Fixer',
               'source_revision': revision, 'source_subtree': str(gs.relative_to(source)),
               'source_binding': identity,
               'msvc_root': str(sdk), 'api_header_sha256': sha256(gs / 'include/pcsx2gs_api.h'),
               'crt_linkage': 'static', 'status': 'started'}
    configure = [winpath(cmake), '-S', winpath(gs), '-B', '.', '-G', 'Ninja',
                 '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_OBJECT_PATH_MAX=220',
                 '-DCMAKE_MAKE_PROGRAM=' + winpath(ninja),
                 '-DCMAKE_C_COMPILER=cl.exe', '-DCMAKE_CXX_COMPILER=cl.exe',
                 '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded']
    build = [winpath(cmake), '--build', '.', '--parallel', str(args.jobs), '--target', 'pcsx2gs']
    # All shell paths are controlled workspace/approved SDK paths, not game names.
    # Refuse shell metacharacters instead of silently misquoting caller paths.
    cwd = winpath(obj).replace('/', '\\')
    setup_win = winpath(setup).replace('/', '\\')
    for value in [cwd, setup_win] + configure + build:
        if any(c in value for c in ' \t"&|<>^!()'):
            parser.error('controlled GS build paths must not contain shell metacharacters')
    command = ('call ' + setup_win + ' && pushd ' + cwd + ' && (' + ' '.join(configure)
               + ' && ' + ' '.join(build) + ') & set AT_GS_RC=!errorlevel! & popd & exit /b !AT_GS_RC!')
    environment = os.environ.copy()
    environment['TEMP'] = winpath(Path(os.environ['AGENT_RUN_DIR']))
    environment['TMP'] = environment['TEMP']
    inherited = [item for item in environment.get('WSLENV', '').split(':')
                 if item and item.split('/')[0] not in {'TEMP', 'TMP'}]
    environment['WSLENV'] = ':'.join(inherited + ['TEMP', 'TMP'])
    try:
        print('Building standalone GS DLL, source ' + PIN, flush=True)
        with log.open('wb') as stream:
            result = subprocess.run(['/mnt/c/Windows/System32/cmd.exe', '/d', '/v:on', '/c', command],
                                    stdout=stream, stderr=subprocess.STDOUT, env=environment, check=False)
        if result.returncode:
            print('\n'.join(log.read_text(errors='replace').splitlines()[-65:]), flush=True)
            raise subprocess.CalledProcessError(result.returncode, 'standalone GS build')
        if helper.source_identity(source, args.source_binding) != identity:
            raise RuntimeError('source changed during GS build')
        destination.mkdir(parents=True)
        for name in ['pcsx2gs.dll', 'pcsx2gs.pdb', 'pcsx2gs.map']:
            if (obj / name).is_file():
                shutil.copy2(obj / name, destination / name)
        if not (destination / 'pcsx2gs.dll').is_file():
            raise RuntimeError('CMake completed without the required DLL')
        shutil.copytree(obj / 'resources', destination / 'resources')
        receipt['payload'] = {str(p.relative_to(destination)): {'size': p.stat().st_size, 'sha256': sha256(p)}
                              for p in sorted(destination.rglob('*')) if p.is_file()}
        receipt['status'] = 'built'
        print('GS DLL: ' + str(destination / 'pcsx2gs.dll'), flush=True)
    except Exception as error:
        receipt['status'] = 'failed'
        receipt['error'] = str(error)
        raise
    finally:
        receipt['elapsed_seconds'] = round(time.time() - started, 3)
        text = json.dumps(receipt, indent=2) + '\n'
        (out / 'build-receipt.json').write_text(text)
        if destination.exists():
            (destination / 'build-receipt.json').write_text(text)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
