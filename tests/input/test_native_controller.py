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


def test_native_controller_host(tmp_path):
    binary = tmp_path / 'native-controller'
    compile_cpp(
        '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
        '-Wl,--gc-sections', ROOT / 'tests/input/native_controller_cpu.cpp',
        ROOT / 'native/at1_native_controller.cpp', RUNTIME / 'runtime/src/iop/sio2.cpp',
        RUNTIME / 'runtime/src/os.cpp',
        '-o', binary,
    )
    run = subprocess.run([binary], capture_output=True, text=True, timeout=20)
    assert run.returncode == 0, run.stdout + run.stderr


def test_retail_controller_aot(raw_aot, tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_controller_units as source

    elf = Path(os.environ['AT1_ELF'])
    destination = tmp_path / 'generated'
    record = source.instrument(raw_aot, destination, elf)
    assert record['module_sources'] == source.binding_sources(ROOT)
    assert {name for name, value in record['files'].items()
            if record['input']['files'][name] != value} == {'unit_0001.cpp', 'unit_0002.cpp'}

    tick = (destination / 'unit_0001.cpp').read_text()
    controls = (destination / 'unit_0002.cpp').read_text()
    assert 'unit_0002(c, 20u, depth + 1u)' in source.span(tick, 0x107e4c, 0x107fb8)
    assert 'unit_0002(c, 71u, depth + 1u)' in source.span(tick, 0x107e4c, 0x107fb8)
    assert '0x00350838u' not in tick and '0x003509E0u' not in tick
    assert '0x00350F68u' not in controls
    assert controls.count('at1_native_controller::set_motors(c)') == 3
    assert 'at1_native_controller::omit_controller_module(c)' in source.span(controls, 0x108c30, 0x108d20)
    assert 'L_00108D20:' in controls
    compile_cpp('-fsyntax-only', '-I' + str(destination),
                destination / 'unit_0001.cpp', destination / 'unit_0002.cpp')

    original = (raw_aot / 'unit_0001.cpp').read_bytes().decode()
    changed = original.replace('L_00107E4C:\n    set32(c.r[29], c.r[29].w[0] - 80u);',
                               'L_00107E4C:\n    set32(c.r[29], c.r[29].w[0] - 64u);', 1)
    assert changed != original
    with pytest.raises(ValueError, match='controller AOT span drift'):
        source.translate_unit('0001', changed)
    invalid = bytearray(elf.read_bytes())
    invalid[0x107e4c - 0xff000] ^= 1
    with pytest.raises(ValueError, match='unsupported retail controller ELF'):
        source.authenticate_elf(invalid)
