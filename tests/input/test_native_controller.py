import os
from pathlib import Path
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
INCLUDES = (
    ROOT / 'native', RUNTIME / 'runtime/include', RUNTIME / 'runtime/src',
    RUNTIME / 'engine/include', RUNTIME / 'host',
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
        ROOT / 'native/at1_native_controller.cpp', RUNTIME / 'runtime/src/iop/sio2.cpp',
        RUNTIME / 'runtime/src/os.cpp',
        *extra, '-o', binary,
    )
    run = subprocess.run([binary], capture_output=True, text=True, timeout=20)
    assert run.returncode == 0, run.stdout + run.stderr


def test_native_controller_host(tmp_path):
    run_controller(tmp_path / 'native-controller')


def test_retail_controller_aot(raw_aot, tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_controller_units as source

    elf = Path(os.environ['AT1_ELF'])
    destination = tmp_path / 'generated'
    record = source.instrument(raw_aot, destination, elf)
    changed_units = [destination / name for name, digest in record['files'].items()
                     if record['input']['files'][name] != digest and name.endswith('.cpp')]
    assert changed_units
    # Other guest routines in these complete units are outside this transaction.
    # Resolve their calls lazily. Entering any unavailable routine fails the run.
    library = tmp_path / 'controller-units.so'
    compile_cpp('-O0', '-fPIC', '-shared', '-mavx2', '-ffp-contract=off',
                '-I' + str(destination), *changed_units, '-o', library)
    run_controller(tmp_path / 'controller-dispatch', '-DAT1_CONTROLLER_AOT', '-I'+str(destination),
                   library, '-Wl,--allow-shlib-undefined')

    # An unsupported retail executable must leave the requested output unpublished.
    invalid = bytearray(elf.read_bytes())
    invalid[0x107e4c - 0xff000] ^= 1
    invalid_elf = tmp_path / 'changed.elf'
    invalid_elf.write_bytes(invalid)
    with pytest.raises(ValueError, match='unsupported retail controller ELF'):
        source.instrument(raw_aot, tmp_path / 'refused', invalid_elf)
    assert not (tmp_path / 'refused').exists()
