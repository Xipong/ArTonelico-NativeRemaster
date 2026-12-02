"""Windows compiler and PE helpers for isolated native startup checks.

This module does not build or publish a second player executable.
"""
from __future__ import annotations
import hashlib
import os
import shutil
from pathlib import Path
import struct
import subprocess

SDK_ROOT = Path(os.environ.get('AT1_SDK_ROOT') or
                (Path(os.environ.get('AT1_WORKSPACE', Path(__file__).resolve().parents[1])) / 'toolchains')).expanduser().resolve()


def find_compiler() -> Path:
    configured = os.environ.get('AT1_WINDOWS_CXX')
    if configured:
        return Path(configured).expanduser().resolve()
    discovered = shutil.which('clang++.exe')
    if discovered:
        return Path(discovered).resolve()
    # Deterministic checkout-relative fallback for the pinned SDK layout.
    return SDK_ROOT / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'


DEFAULT_CXX = find_compiler()


def require_compiler(compiler: Path | None = None) -> Path:
    compiler = compiler or find_compiler()
    if not compiler.is_file():
        raise RuntimeError(f'Windows C++ compiler is unavailable: {compiler}; '
                           'set AT1_WINDOWS_CXX or AT1_SDK_ROOT')
    return compiler


def powershell_command() -> str:
    configured = os.environ.get('AT1_WINDOWS_POWERSHELL')
    command = configured or shutil.which('powershell.exe')
    if command and (Path(command).is_file() or shutil.which(command)):
        return command
    raise RuntimeError('Windows PowerShell is unavailable; set AT1_WINDOWS_POWERSHELL '
                       'or place powershell.exe on PATH')


FLAGS = ['-std=c++20', '-O2', '-g0', '-static', '-mwindows', '-Wall', '-Wextra', '-Werror',
         '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00', '-Wl,--no-insert-timestamp']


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
        raise ValueError('test executable must be Windows x64 GUI PE32+')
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
    # This static startup fixture has no delayed feature DLLs. Refuse a future change
    # rather than certifying only its ordinary imports as dependency closure.
    delay_rva, delay_size = struct.unpack_from('<II', data, opt + 112 + 13 * 8)
    if delay_rva or delay_size:
        raise ValueError('startup fixture unexpectedly has delayed PE imports; inventory before publishing')
    forbidden = ('libc++', 'libwinpthread', 'libunwind', 'msvcp', 'vcruntime')
    if any(name.lower().startswith(forbidden) for name in imports):
        raise ValueError('startup fixture unexpectedly requires compiler runtime DLLs')
    return {'machine': 'x64', 'subsystem': 'Windows GUI (no console window)', 'imports': sorted(imports), 'delayed_imports': []}

