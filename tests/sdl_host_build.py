"""Build the window host against the installed SDL2 development files."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess

from native_fixture_build import NativeProgram, runtime_core
from unittest import SkipTest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'


def window_sources():
    host = RUNTIME / 'host'
    return [host / 'window.cpp', *sorted((runtime_core() / 'host/window').glob('*.cpp')), *sorted((host / 'window').glob('*.cpp'))]


def source_function(source, signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


def sdl_flags():
    include = os.environ.get('AT1_SDL_INCLUDE') or os.environ.get('SDL2_INCLUDE_DIR')
    library = os.environ.get('AT1_SDL_LIBRARY') or os.environ.get('SDL2_LIBRARY')
    if include:
        cflags, libs = ['-I' + include], [library or '-lSDL2']
    elif shutil.which('pkg-config') and subprocess.run(['pkg-config', '--exists', 'sdl2']).returncode == 0:
        cflags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', 'sdl2'], text=True))
        libs = shlex.split(subprocess.check_output(['pkg-config', '--libs', 'sdl2'], text=True))
    elif config := shutil.which('sdl2-config'):
        cflags = shlex.split(subprocess.check_output([config, '--cflags'], text=True))
        libs = shlex.split(subprocess.check_output([config, '--libs'], text=True))
    else:
        raise SkipTest('SDL2 development files required for the window host')
    if os.name == 'nt':
        cflags.append('-DSDL_MAIN_HANDLED')  # fixtures supply their own console main
    return cflags, libs


def run_keymap_fixture(cpp, directory):
    compiler = os.environ.get('CXX') or shutil.which('c++')
    if not compiler:
        raise SkipTest('C++20 compiler unavailable')
    binary = Path(directory) / cpp.stem
    includes = [directory, RUNTIME / 'host', ROOT / 'native', RUNTIME / 'runtime/include']
    NativeProgram((cpp, RUNTIME / 'host/keymap.cpp'), includes=tuple(includes),
                  flags=('-O2',), compiler=compiler, compiler_env=None, sdl=True).build(binary)
    subprocess.run([binary], check=True, timeout=30)


def build(exe, fixture, *extra, wraps=(), sanitize=False, unicode_main=False):
    host = RUNTIME / 'host'
    runtime = RUNTIME / 'runtime'
    generated = exe.parent / 'generated'
    assets = Path(os.environ.get('AT1_PLAYER_ASSETS', ROOT / 'assets'))
    subprocess.run(['cmake', f'-DAT1_CURSOR_ASSETS={assets / "cursors"}',
                    f'-DAT1_CURSOR_HEADER={generated / "at1_cursor_art.hpp"}',
                    '-P', RUNTIME / 'cmake/embed-cursors.cmake'],
                   check=True, timeout=30)
    includes = [generated, host, runtime/'include', runtime/'src', runtime/'src/iop',
                RUNTIME/'engine/include', ROOT/'native']
    flags = ('-O1', '-ffunction-sections', '-fdata-sections', '-pthread')
    if sanitize:
        flags += ('-fsanitize=undefined', '-fno-sanitize-recover=all')
    sources = (fixture, host / 'keymap.cpp', runtime_core() / 'runtime/src/os.cpp', *extra)
    link = ('-Wl,--gc-sections', *('-Wl,--wrap=' + name for name in wraps))
    entry = None
    if os.name == 'nt':
        if unicode_main:
            link += ('-municode',)
        # COFF resolves even unused guest/renderer calls in host translation units.
        if 'clang' in Path(shlex.split(os.environ.get('CXX') or 'c++')[0]).name:
            entry, sources = sources[0], sources[1:]
    return NativeProgram(
        sources, llvm_entry=entry, includes=tuple(includes), flags=flags,
        sdl=True, timeout=240, link=link,
    ).build(exe)
