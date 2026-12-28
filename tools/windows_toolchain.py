"""Windows compiler and PE helpers for isolated native startup checks.

This module does not build or publish a second player executable.
"""
from __future__ import annotations
import hashlib
import os
import re
import shutil
from pathlib import Path
import struct
import subprocess


PROJECT = Path(__file__).resolve().parents[1]
# Workspace layout: <root>/projects/<checkout> and <root>/toolchains.
WORKSPACE = PROJECT.parent.parent if PROJECT.parent.name == 'projects' else PROJECT
SDK_ROOT = Path(os.environ.get('AT1_SDK_ROOT') or
                (Path(os.environ.get('AT1_WORKSPACE') or WORKSPACE) / 'toolchains')).expanduser().resolve()
CXX = 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
CMAKE = 'cmake-windows/cmake-3.31.8-windows-x86_64/bin/cmake.exe'
NINJA = 'ninja-windows/ninja.exe'
DEPS = 'ps2-native-deps/windows-x64'


def find_compiler() -> Path:
    configured = os.environ.get('AT1_WINDOWS_CXX')
    if configured:
        return Path(configured).expanduser().resolve()
    return SDK_ROOT / CXX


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


def winpath(path: str | os.PathLike[str]) -> str:
    path = Path(path).resolve()
    if os.name == 'nt':
        return str(path)
    return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()


def windows_env(out: Path, base: dict[str, str] | None = None) -> dict[str, str]:
    env = (os.environ if base is None else base).copy()
    env['TEMP'] = env['TMP'] = winpath(out)
    if os.name != 'nt':
        items = [s for s in env.get('WSLENV', '').split(':') if s and s.split('/')[0] not in {'TEMP', 'TMP'}]
        env['WSLENV'] = ':'.join(items + ['TEMP', 'TMP'])
    return env


# Windows 10/11 components, not an arbitrary '*.dll' exemption. API sets are OS contracts.
SYSTEM_DLLS = set(('advapi32 bcrypt bcryptprimitives combase comdlg32 d3d11 d3d12 d3dcompiler_47 dxgi gdi32 '
                   'imm32 kernel32 msvcrt ntdll ole32 oleaut32 opengl32 rpcrt4 setupapi shell32 user32 userenv '
                   'version winmm ws2_32').split())


def pe_imports(path: Path, *, static_gui=False) -> dict:
    """Strict PE32+ import and delay-import reader; does not load any executable."""
    def image_imports(stream):
        extent = os.fstat(stream.fileno()).st_size

        def read(offset, size):
            if offset + size > extent:
                raise ValueError('PE range outside file')
            stream.seek(offset)
            data = stream.read(size)
            if len(data) != size:
                raise ValueError('short PE read')
            return data

        dos = read(0, 64)
        if dos[:2] != b'MZ':
            raise ValueError('not a PE image')
        pe = struct.unpack_from('<I', dos, 0x3c)[0]
        header = read(pe, 24)
        if header[:4] != b'PE\0\0':
            raise ValueError('invalid PE signature')
        machine, count = struct.unpack_from('<HH', header, 4)
        optsize = struct.unpack_from('<H', header, 20)[0]
        if machine != 0x8664 or optsize < 240 or count > 96:
            raise ValueError('expected x64 PE32+ image')
        optional = read(pe + 24, optsize)
        if struct.unpack_from('<H', optional)[0] != 0x20b:
            raise ValueError('expected x64 PE32+ image')
        if static_gui and struct.unpack_from('<H', optional, 68)[0] != 2:
            raise ValueError('startup fixture must use the Windows GUI subsystem')
        table = read(pe + 24 + optsize, 40 * count)
        sections = []
        for i in range(count):
            _, rva, size, raw = struct.unpack_from('<4I', table, 40 * i + 8)
            if raw + size > extent:
                raise ValueError('PE section outside file')
            sections.append((rva, size, raw))

        def at(rva, size):
            for start, length, raw in sections:
                if start <= rva and rva + size <= start + length:
                    return raw + rva - start
            raise ValueError('unmapped PE RVA')

        def name(rva):
            start = at(rva, 1)
            data = read(start, min(256, extent - start))
            end = data.find(b'\0')
            if end < 0:
                raise ValueError('unterminated PE import name')
            value = data[:end].decode('ascii').lower()
            if not re.fullmatch(r'[a-z0-9_.+\-]+\.dll', value):
                raise ValueError('invalid PE import name')
            at(rva, end + 1)
            return value

        result = {}
        for kind, index, width in [('imports', 1, 20), ('delay_imports', 13, 32)]:
            rva, size = struct.unpack_from('<II', optional, 112 + 8 * index)
            if static_gui and kind == 'imports' and not rva:
                raise ValueError('startup fixture has no PE import directory')
            if static_gui and kind == 'delay_imports' and (rva or size):
                raise ValueError('startup fixture unexpectedly has delayed PE imports')
            names = set()
            if bool(rva) != bool(size):
                raise ValueError('invalid PE directory')
            if rva:
                if size > 1 << 20:
                    raise ValueError('oversized PE import directory')
                directory = read(at(rva, size), size)
                for offset in range(0, size - width + 1, width):
                    fields = struct.unpack_from('<' + 'I' * (width // 4), directory, offset)
                    if not any(fields):
                        break
                    if kind == 'delay_imports' and fields[0] != 1:
                        raise ValueError('unsupported non-RVA delay imports')
                    names.add(name(fields[3] if kind == 'imports' else fields[1]))
                else:
                    raise ValueError('unterminated PE import directory')
            result[kind] = sorted(names)
        return result

    try:
        with path.open('rb') as stream:
            return image_imports(stream)
    except (struct.error, UnicodeError, ValueError) as error:
        raise ValueError('PE dependency inventory failed for ' + path.name + ': ' + str(error)) from error


def pe_info(path: Path) -> dict:
    """Verify the statically linked startup fixture and its GUI subsystem."""
    imports = pe_imports(path, static_gui=True)['imports']
    forbidden = ('libc++', 'libwinpthread', 'libunwind', 'msvcp', 'vcruntime')
    if any(name.startswith(forbidden) for name in imports):
        raise ValueError('startup fixture unexpectedly requires compiler runtime DLLs')
    return {'machine': 'x64', 'subsystem': 'Windows GUI (no console window)', 'imports': imports, 'delayed_imports': []}


def dependency_records(images):
    """Match normal and delayed imports to files at the bundle root or Windows."""
    roots = {name.casefold(): name for name in images if '/' not in name}
    if len(roots) != sum('/' not in name for name in images):
        raise ValueError('duplicate case-insensitive Windows binary name')
    for name, path in images.items():
        info = pe_imports(path)
        resolutions = {}
        for kind, deps in info.items():
            for dep in deps:
                if dep in roots:
                    resolution = roots[dep]
                elif dep.removesuffix('.dll') in SYSTEM_DLLS or dep.startswith(('api-ms-win-', 'ext-ms-win-')):
                    resolution = 'Windows 10/11 system component'
                else:
                    raise ValueError('unbundled runtime dependency: ' + name + ' -> ' + dep)
                resolutions[kind + ':' + dep] = resolution
        yield name, info, resolutions


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description='Check DLL dependencies of an extracted Windows PLAYER')
    parser.add_argument('directory', type=Path, help='directory containing ArTonelico.exe and its DLLs')
    directory = parser.parse_args().directory
    try:
        images = {p.name: p for p in directory.iterdir() if p.suffix.lower() in ('.exe', '.dll')}
        if 'artonelico.exe' not in {name.casefold() for name in images}:
            raise ValueError('missing ArTonelico.exe')
        for name, _, resolutions in dependency_records(images):
            print(name, *sorted(resolutions), sep='\n  ')
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + '\n')
