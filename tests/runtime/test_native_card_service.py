import hashlib
import os
from pathlib import Path
import subprocess
import zipfile

import pytest

from aot_slices import unit_source
from native_compilation_fixture import compilation
from aot_stage import source_block

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
INCLUDES = (
    ROOT / 'native', RUNTIME / 'runtime/include', RUNTIME / 'runtime/src',
    RUNTIME / 'engine/include', RUNTIME / 'host',
)


def build(*arguments):
    command = [os.environ.get('CXX', 'clang++'), '-std=c++20',
               *('-I' + str(path) for path in INCLUDES), *map(str, arguments)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=100)
    assert result.returncode == 0, result.stdout + result.stderr


@pytest.fixture(scope='module')
def witness(tmp_path_factory):
    result = tmp_path_factory.mktemp('card-executable') / 'native-card'
    build_witness(result)
    return result


def build_witness(result, *extra):
    build(
        '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-pthread', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        *extra,
        ROOT / 'tests/runtime/native_card_service_cpu.cpp', ROOT / 'native/at1_card_service.cpp',
        RUNTIME / 'runtime/src/iop/card_filesystem.cpp', RUNTIME / 'runtime/src/iop/sio2.cpp',
        ROOT / 'native/at1_native_controller.cpp', RUNTIME / 'runtime/src/os.cpp', '-o', result,
    )


@pytest.mark.parametrize('kind', ['blank', 'retail'])
def test_native_card_save_load(tmp_path, witness, kind):
    path = tmp_path / 'isolated.ps2'
    if kind == 'retail':
        source = os.environ.get('AT1_CARD_ORACLE')
        if not source:
            pytest.skip('requires isolated AT1_CARD_ORACLE retail fixture ZIP')
        with zipfile.ZipFile(source) as archive:
            original = archive.read('card.ps2')
        assert hashlib.sha256(original).hexdigest() in {
            '698a69d6830be30a3ed91338241ab2f07f788669a7204302bf3e89e2675bb099',
            '8438cb26c396209c326215626dfb0ebb5a575e8debe8e33f71a0829d957a7298',
            '7c39b9ee880572b71e46bd848b019101a910aaa427f0b5d95a4e60ff6e93e30e',
        }
        path.write_bytes(original)
    env = os.environ.copy()
    env.pop('PS2_PC_DEFAULT_CARD', None)
    result = subprocess.run([witness, path, kind], env=env, capture_output=True, text=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr


def test_card_retail_aot(raw_aot, tmp_path):
    product = compilation('card', raw=raw_aot)
    sdk = product.files['unit_0094.cpp'].decode()
    for name in ('unit_0002.cpp', 'unit_0094.cpp'):
        (tmp_path / name).write_bytes(product.files[name])
    build('-fsyntax-only', '-I' + str(raw_aot), tmp_path / 'unit_0002.cpp', tmp_path / 'unit_0094.cpp')

    # Execute the real authored presence, directory and completion wrappers.
    # Only unrelated dispatch entries and the graphics callback are isolated.
    raw_menu = (raw_aot / 'unit_000E.cpp').read_text()

    def selected_unit(number, source, spans):
        body = ''.join(source_block(source, lo, hi) for lo, hi in spans)
        return unit_source(source, number, body)

    menu = selected_unit('000E', raw_menu, ((0x13A504, 0x13A528), (0x13B208, 0x13B250),
                                           (0x13AE84, 0x13AF28), (0x13A60C, 0x13A654)))
    libmc2 = selected_unit('0094', sdk, ((0x351F38, 0x352068), (0x3527C8, 0x352870), (0x352870, 0x352898)))
    source = tmp_path / 'authored_card_menu.cpp'
    source.write_text('\n'.join(('#include "units.hpp"', '#include "at1_card_service.hpp"',
                                 '#include <stdexcept>', 'namespace gen { using namespace ps2;',
                                 menu, libmc2, '}', '')))
    executable = tmp_path / 'authored-card-menu'
    build_witness(executable, '-DAT1_CARD_MENU_WITNESS', '-Wno-unused-label', '-I' + str(raw_aot), source)
    env = os.environ.copy()
    env.pop('PS2_PC_DEFAULT_CARD', None)
    result = subprocess.run([executable, tmp_path / 'menu.ps2', 'blank'], env=env, capture_output=True,
                            text=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr
