import os
from pathlib import Path
import subprocess

import pytest

from native_compilation_fixture import compilation, compile_sources
from native_fixture_build import core_includes

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
INCLUDES = (
    ROOT / 'native', RUNTIME / 'runtime/include', RUNTIME / 'runtime/src',
    RUNTIME / 'engine/include', RUNTIME / 'host', *core_includes(),
)


def compile_cpp(*args):
    command = [os.environ.get('CXX', 'clang++'), '-std=c++20',
               *('-I' + str(path) for path in INCLUDES), *map(str, args)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr


def run_controller(binary, *extra):
    compile_cpp(
        '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
        '-Wl,--gc-sections', ROOT / 'tests/input/native_controller_cpu.cpp',
        ROOT / 'native/at1_native_controller.cpp',
        *extra, '-o', binary,
    )
    run = subprocess.run([binary], capture_output=True, text=True, timeout=20)
    assert run.returncode == 0, run.stdout + run.stderr


def test_native_controller_host(tmp_path):
    run_controller(tmp_path / 'native-controller')


def test_retail_controller_aot(raw_aot, tmp_path):
    elf = Path(os.environ['AT1_ELF'])
    destination = tmp_path / 'generated'
    compilation('controller', raw=raw_aot, elf=elf).write(destination)
    units = [destination / name for name in ('unit_0001.cpp', 'unit_0002.cpp', 'unit_00B5.cpp')]
    assert all(path.read_bytes() != (raw_aot / path.name).read_bytes() for path in units[:2])
    # Other guest routines in these complete units are outside this transaction.
    # Resolve their calls lazily. Entering any unavailable routine fails the run.
    library = tmp_path / 'controller-units.so'
    compile_cpp('-O0', '-fPIC', '-shared', '-mavx2', '-ffp-contract=off',
                '-I' + str(destination), *units, '-o', library)
    run_controller(tmp_path / 'controller-dispatch', '-DAT1_CONTROLLER_AOT', '-I'+str(destination),
                   library, '-Wl,--allow-shlib-undefined')

    # An unsupported retail executable must leave the requested output unpublished.
    invalid = bytearray(elf.read_bytes())
    invalid[0x107e4c - 0xff000] ^= 1
    invalid_elf = tmp_path / 'changed.elf'
    invalid_elf.write_bytes(invalid)
    with pytest.raises(ValueError, match='ELF'):
        compile_sources(raw_aot, invalid_elf, through='controller').write(tmp_path / 'refused')
    assert not (tmp_path / 'refused').exists()
