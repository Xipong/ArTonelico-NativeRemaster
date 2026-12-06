"""Build the window host against the installed SDL2 development files."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'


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
        pytest.skip('SDL2 development files required for the window host')
    return cflags, libs


def build(exe, fixture, *extra, wraps=(), sanitize=False):
    cflags, libs = sdl_flags()
    host = RUNTIME / 'host'
    runtime = RUNTIME / 'runtime'
    compiler = shlex.split(os.environ.get('CXX') or 'c++')
    generated = exe.parent / 'generated'
    subprocess.run(['cmake', f'-DAT1_CURSOR_ASSETS={ROOT / "assets/cursors"}',
                    f'-DAT1_CURSOR_HEADER={generated / "at1_cursor_art.hpp"}',
                    '-P', RUNTIME / 'cmake/embed-cursors.cmake'],
                   check=True, timeout=30)
    includes = [generated, host, runtime/'include', runtime/'src', runtime/'src/iop',
                RUNTIME/'engine/include', ROOT/'native']
    subprocess.run([*compiler, '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections',
                    *(['-fsanitize=undefined', '-fno-sanitize-recover=all'] if sanitize else []),
                    *('-Wl,--wrap=' + name for name in wraps), *cflags, *['-I'+str(p) for p in includes],
                    fixture, host/'keymap.cpp', runtime/'src/os.cpp',
                    *extra, *libs, '-pthread', '-Wl,--gc-sections', '-o', exe],
                   check=True, timeout=240)
