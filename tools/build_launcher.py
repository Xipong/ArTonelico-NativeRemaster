#!/usr/bin/env python3
"""Build ONLY the portable native launcher using the existing Windows llvm-mingw.

Use agent-storage run; no package installs, SDK discovery or runtime/game builds.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess

PROJECT = Path(__file__).resolve().parents[1]
DEFAULT_CXX = Path('/home/xipong/agent-work-main/toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe')
EXPECTED_ELF = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
FLAGS = ['-std=c++20', '-O2', '-g0', '-static', '-municode', '-mwindows', '-Wall', '-Wextra', '-Werror',
         '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00', '-Wl,--no-insert-timestamp']
LIBRARIES = ['-lbcrypt', '-lshell32', '-lcomdlg32', '-luser32', '-lgdi32', '-lole32', '-luuid']
SOURCES = ['native/port_launcher.cpp', 'native/at1_launcher_frontend.cpp']
SOURCE_BINDINGS = [*SOURCES, 'native/at1_launcher_frontend.hpp', 'native/at1_player_settings.hpp', 'native/at1_battle_text.hpp',
                   'native/at1_utf8.hpp', 'tools/build_launcher.py', 'config/launcher-defaults.ini']


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def winpath(path: Path) -> str:
    if os.name == 'nt':
        return str(path.resolve())
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def windows_env(out: Path) -> dict[str, str]:
    env = os.environ.copy()
    env['TEMP'] = env['TMP'] = winpath(out)
    if os.name != 'nt':
        items = [s for s in env.get('WSLENV', '').split(':') if s and s.split('/')[0] not in {'TEMP', 'TMP'}]
        env['WSLENV'] = ':'.join(items + ['TEMP', 'TMP'])
    return env


def pe_info(path: Path) -> dict:
    """Bounded import inventory; verifies x64 GUI artifact without extra tooling."""
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        raise ValueError('not a PE executable')
    machine, count = struct.unpack_from('<HH', data, pe + 4)
    optsize = struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    subsystem = struct.unpack_from('<H', data, opt + 68)[0]
    if machine != 0x8664 or magic != 0x20b or subsystem != 2:
        raise ValueError('launcher must be Windows x64 GUI PE32+')
    sections = []
    for i in range(count):
        off = opt + optsize + i * 40
        size, rva, rawsize, raw = struct.unpack_from('<4I', data, off + 8)
        sections.append((rva, max(size, rawsize), raw))

    def at(rva):
        for start, size, raw in sections:
            if start <= rva < start + size:
                return raw + rva - start
        raise ValueError('unmapped PE RVA')

    imports = []
    rva, length = struct.unpack_from('<II', data, opt + 112 + 8)
    off = at(rva)
    for i in range(min(length // 20, 1024)):
        descriptor = struct.unpack_from('<5I', data, off + i * 20)
        if not any(descriptor):
            break
        pos = at(descriptor[3])
        imports.append(data[pos:data.index(0, pos)].decode('ascii'))
    else:
        raise ValueError('unterminated PE import table')
    # This static launcher has no delayed feature DLLs. Refuse a future change
    # rather than certifying only its ordinary imports as dependency closure.
    delay_rva, delay_size = struct.unpack_from('<II', data, opt + 112 + 13 * 8)
    if delay_rva or delay_size:
        raise ValueError('launcher unexpectedly has delayed PE imports; inventory before publishing')
    forbidden = ('libc++', 'libwinpthread', 'libunwind', 'msvcp', 'vcruntime')
    if any(name.lower().startswith(forbidden) for name in imports):
        raise ValueError('launcher unexpectedly requires compiler runtime DLLs')
    return {'machine': 'x64', 'subsystem': 'Windows GUI (no console window)', 'imports': sorted(imports), 'delayed_imports': []}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', type=Path, default=DEFAULT_CXX)
    parser.add_argument('--publish', type=Path, help='new private directory: retain EXE + source-bound receipt only')
    args = parser.parse_args()
    if not os.environ.get('AGENT_OUT_DIR'):
        parser.error('run through agent-storage run')
    if args.publish and args.publish.exists():
        parser.error('publish destination already exists; do not overwrite a settled artifact')
    cxx = args.cxx.resolve(strict=True)
    out = Path(os.environ['AGENT_OUT_DIR']) / 'launcher'
    out.mkdir()
    exe = out / 'ArTonelicoLauncher.exe'
    bound_paths = [PROJECT / name for name in SOURCE_BINDINGS]
    bound = {str(p.relative_to(PROJECT)): digest(p) for p in bound_paths}
    command = [str(cxx), *FLAGS, *(winpath(PROJECT / name) for name in SOURCES), *LIBRARIES, '-o', winpath(exe)]
    env = windows_env(out)
    result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=180)
    if result.returncode:
        raise RuntimeError(f'launcher compilation exit {result.returncode}:\n{result.stdout}\n{result.stderr}')
    exe.chmod(0o755)
    if any(digest(p) != bound[str(p.relative_to(PROJECT))] for p in bound_paths):
        raise RuntimeError('launcher sources changed during compilation; do not publish')
    version = subprocess.check_output([str(cxx), '--version'], env=env, text=True).splitlines()[0]
    receipt = {'schema': 1, 'artifact': {'name': exe.name, 'bytes': exe.stat().st_size, 'sha256': digest(exe), **pe_info(exe)},
               'source_files': bound, 'compiler': {'path': str(cxx), 'version': version, 'sha256': digest(cxx)},
               'compile_flags': FLAGS, 'libraries': LIBRARIES, 'accepted_boot2': 'SLPS_256.04', 'accepted_elf_sha256': EXPECTED_ELF,
               'scope': 'launcher only; no runtime build/game launch/Proton test',
               'frontend': {'technology': 'native Win32 Unicode controls + GDI, no WebView',
                            'entry': 'ordinary launch => original game; System => PC settings; F1 debug menu; --frontend legacy tools; diagnostics direct',
                            'persistence': 'selected user-data/player-settings.ini; optional portable anchor/player-location.ini; atomic UTF-8 overlay; base INI unchanged',
                            'fps_limit': '0..2147483647 => PS2_PRESENT_FPS, default60; maximum output FPS, not new animation frames',
                            'cursor_scale': 'auto|100|150|200 => PS2_CURSOR_SCALE',
                            'speed_mode': 'no_limit=0|1 => PS2_NO_LIMIT; default normal; --no-limit per-run override'},
               'game_data': {'default': 'game-data beside the launcher; override with --game-data DIR',
                             'requires': ['boot.elf', 'disc.at1layout'],
                             'magic': 'AT1LAY01',
                             'argv': 'ArTonelico.exe boot.elf --disc disc.at1layout ...',
                             'validation': 'actual MIPS ELF SHA256 and layout magic; full component admission belongs to the runtime'},
               'renderers': {'default': 'native', 'choices': ['native', 'pcsx2'],
                             'hd_replacements': 'explicit textures directory: native PS2_NATIVE_TEXTURES or pcsx2 PS2_PCSX2_GS_TEXTURES',
                             'hd_disable': '--no-hd overrides INI textures for this run; conflicts with --textures; config unchanged',
                             'native_snapshot': 'P6 PPM', 'pcsx2_snapshot': 'BMP'},
               'game_options': {'widescreen': 'source-bound projection core; default off; experimental',
                                'no_limit': '--no-limit sets PS2_NO_LIMIT=1 for this run; default limiter enabled; unpaced gameplay/audio, not visual interpolation',
                                'skip_opening': 'title opening via original cleanup; default off'},
               'native_text': {'default': 'language=japanese; inert unless explicit advanced text settings; inherited PS2_* removed',
                               'languages': ['japanese', 'ru-opening'],
                               'ru_opening': {'text_package': 'localization/ru-opening/opening.at1ru',
                                              'ui_text_package': 'localization/ru-opening/basic-ui.at1ui',
                                              'text_mode': 'present', 'text_proportional': '1',
                                              'custom_package_or_mode_conflict': 'refuse; never silently overwrite'},
                               'requires': ['text_package', 'text_mode=present|observe'],
                               'optional': ['ui_text_package', 'text_source'],
                               'editable_dialogue': {'setting': 'text_edits', 'option': '--text-edits FILE|off',
                                                     'environment': 'PS2_AT1_TEXT_EDITS',
                                                     'ru_opening_default': 'localization/ru-opening/opening.at1text'},
                               'component_source': 'actual boot ELF and RPK from the component layout; no separate extracted source directory required',
                               'font_profiles': ['mplus-rounded-medium', 'pt-serif-caption'],
                               'default_font_profile': 'mplus-rounded-medium', 'default_proportional': '1',
                               'source_members': ['SLPS_256.04', 'RPK.BIN']},
               'native_labels': {'bundled_optional': 'localization/ru-opening/menu.at1labels',
                                 'setting': 'native_labels_package', 'environment': 'PS2_AT1_NATIVE_LABELS',
                                 'requires': 'renderer=native and language=ru-opening',
                                 'absence': 'original sprite fallback; no implicit dialogue font adoption',
                                 'validation': 'existing non-reparse file outside user-data; format/source/font validation in runtime'},
               'battle_text': {'bundled_optional': 'localization/ru-opening/battle.at1text', 'setting': 'battle_text',
                               'option': '--battle-text FILE|off', 'environment': 'PS2_AT1_BATTLE_TEXT',
                               'requires': 'native renderer, ru-opening and compatible native caption catalog'},
               'reparse_guard': 'checks all components below canonical drive/UNC share root; permits root mappings only',
               'runtime_dependency': 'Windows x64 OS DLLs only; no compiler/WSL/SDK needed by launcher'}
    receipt_path = out / 'launcher-build.json'
    receipt_path.write_text(json.dumps(receipt, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    if args.publish:
        args.publish.mkdir(parents=True, exist_ok=False)
        for p in [exe, receipt_path]:
            shutil.copy2(p, args.publish / p.name)
        # Exact external target readback, not merely successful copy acknowledgment.
        for p in [exe, receipt_path]:
            if digest(args.publish / p.name) != digest(p):
                raise RuntimeError('published artifact readback mismatch')
    print(json.dumps({'output': str(args.publish or out), 'artifact': receipt['artifact']}, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
