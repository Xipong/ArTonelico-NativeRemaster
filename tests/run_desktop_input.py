#!/usr/bin/env python3
"""Build/run NO-GAME native SDL input regressions on a private Win32 desktop.

Run through agent-storage. Reuses the installed llvm-mingw and SDL SDK. No game
launch, user input, global keyboard polling, package install, or save access.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess


def winpath(path: Path) -> str:
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--sdk-root', type=Path, default=os.environ.get('AT1_SDK_ROOT'),
                        help='Windows toolchain SDK root (or AT1_SDK_ROOT)')
    args = parser.parse_args()
    if args.sdk_root is None or not args.sdk_root.is_dir():
        parser.error('Windows SDK root is unavailable; supply --sdk-root or AT1_SDK_ROOT')
    for key in ('AGENT_RUN_DIR', 'AGENT_OUT_DIR'):
        if not os.environ.get(key) or not Path(os.environ[key]).is_dir():
            parser.error(f'{key} must name an existing isolated working directory')
    out = Path(os.environ['AGENT_OUT_DIR'])
    runtime = args.runtime.resolve(strict=True)
    sdk = args.sdk_root.resolve(strict=True)
    compiler = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
    sdl = sdk / 'ps2-native-deps/windows-x64/sdl2'
    for path in (compiler, sdl / 'include/SDL2/SDL.h', sdl / 'bin/SDL2.dll'):
        if not path.is_file():
            parser.error('missing Windows input fixture dependency: ' + str(path))
    harness = Path(__file__).with_name('desktop_input_win32.cpp').resolve(strict=True)
    exe = out / 'desktop-input.exe'
    report = out / 'desktop-input-native.json'
    env = os.environ.copy()
    env['TEMP'] = env['TMP'] = winpath(Path(os.environ['AGENT_RUN_DIR']))
    env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':') if s and s.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
    sources = [runtime / 'host/window.cpp', runtime / 'host/keymap.cpp', runtime / 'host/keymap.hpp',
               runtime / 'host/desktop_input.hpp', runtime / 'host/desktop_pointer.hpp', runtime / 'host/native_snapshot.hpp',
               runtime / 'host/at1_host_input.hpp', runtime / 'host/at1_cursor.hpp',
               Path(__file__).resolve().parents[1] / 'native/at1_input_prompts.hpp', harness, Path(__file__).resolve()]
    # Preserve legacy runtime fixtures; bind the new adjacent dependency only
    # when this selected transport actually includes the extracted protocol.
    if '#include "native_input_protocol.hpp"' in (runtime / 'host/desktop_pointer.hpp').read_text():
        protocol=runtime / 'host/native_input_protocol.hpp'
        sources.append(protocol)
        if '#include "../runtime/include/native_input_geometry.hpp"' in protocol.read_text():
            sources.append(runtime / 'runtime/include/native_input_geometry.hpp')
    if any('#include "native_input_coordinates.hpp"' in (runtime / 'host' / name).read_text()
           for name in ('desktop_input.hpp', 'desktop_pointer.hpp')):
        sources.append(runtime / 'host/native_input_coordinates.hpp')
    if '#include "native_button_state.hpp"' in (runtime / 'host/desktop_input.hpp').read_text():
        sources.append(runtime / 'host/native_button_state.hpp')
    for header in ('native_action_state.hpp', 'source_pad_projection.hpp', 'sdl_input_events.hpp'):
        if f'#include "{header}"' in (runtime / 'host/desktop_input.hpp').read_text():
            sources.append(runtime / 'host' / header)
    if '#include "input_dispatcher.hpp"' in (runtime / 'host/window.cpp').read_text():
        sources += [runtime / 'host/input_dispatcher.hpp',
                    Path(__file__).resolve().parents[1] / 'native/at1_input_events.hpp']
    if '#include "at1_window_ui.hpp"' in (runtime / 'host/desktop_input.hpp').read_text():
        for header in ('at1_window_ui.hpp', 'at1_native_ui.hpp', 'at1_ui_coordinates.hpp'):
            sources.append(Path(__file__).resolve().parents[1] / 'native' / header)
    if '../runtime/include/at1_source_playout.hpp' in (runtime / 'host/desktop_pointer.hpp').read_text():
        sources.append(runtime / 'runtime/include/at1_source_playout.hpp')
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in sources}
    flags = ['-std=c++20', '-O2', '-g0', '-static', '-municode', '-DSDL_MAIN_HANDLED', '-Wall', '-Wextra', '-Werror',
             '-I' + winpath(Path(__file__).resolve().parents[1] / 'native'), '-I' + winpath(runtime / 'host'), '-I' + winpath(runtime / 'runtime/include'), '-I' + winpath(sdl / 'include/SDL2')]
    command = [str(compiler), *flags, winpath(harness), winpath(runtime / 'host/keymap.cpp'),
               '-L' + winpath(sdl / 'lib'), '-lSDL2.dll', '-luser32', '-o', winpath(exe)]
    receipt = {'schema': 1, 'scope': 'NO GAME SDL/Win32 input on private non-input desktop', 'sources': hashes,
               'compiler': str(compiler), 'commands': [command], 'status': 'started'}
    try:
        result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=180)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        shutil.copy2(sdl / 'bin/SDL2.dll', out / 'SDL2.dll')
        exe.chmod(0o755)
        run = [str(exe), winpath(report)]
        receipt['commands'].append(run)
        result = subprocess.run(run, env=env, capture_output=True, text=True, timeout=45)
        if report.exists():
            receipt['native'] = json.loads(report.read_text())
        if result.returncode:
            raise RuntimeError(f'native harness exit {result.returncode}: {receipt.get("native", {})} {result.stdout} {result.stderr}')
        # Syntax-check the actual integration unit too; renderer/build ownership
        # remains with the parent. No game-generated sources are compiled here.
        syntax = [str(compiler), *flags, '-fsyntax-only', winpath(runtime / 'host/window.cpp')]
        receipt['commands'].append(syntax)
        result = subprocess.run(syntax, env=env, capture_output=True, text=True, timeout=120)
        if result.returncode:
            raise RuntimeError('window.cpp syntax: ' + result.stdout + result.stderr)
        if any(hashlib.sha256(p.read_bytes()).hexdigest() != hashes[str(p)] for p in sources):
            raise RuntimeError('owned input sources drifted during test')
        receipt['status'] = 'passed'
    except Exception as error:
        receipt['status'] = 'failed'
        receipt['error'] = str(error)
    (out / 'desktop-input-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps(receipt, indent=2))
    return 0 if receipt['status'] == 'passed' else 1


if __name__ == '__main__':
    raise SystemExit(main())
