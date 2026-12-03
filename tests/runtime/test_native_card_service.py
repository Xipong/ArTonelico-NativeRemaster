import hashlib
import os
from pathlib import Path
import re
import subprocess
import zipfile

import pytest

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
        '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        *extra,
        ROOT / 'tests/runtime/native_card_service_cpu.cpp', ROOT / 'native/at1_card_service.cpp',
        RUNTIME / 'runtime/src/iop/card_filesystem.cpp', RUNTIME / 'runtime/src/iop/sio2.cpp',
        RUNTIME / 'runtime/src/os.cpp', '-o', result,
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


def test_card_retail_aot(raw_aot, tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_card_units as card
    import instrument_controller_units as controller

    elf = Path(os.environ['AT1_ELF']).read_bytes()
    card.authenticate_elf(elf)
    raw_module = (raw_aot / 'unit_0002.cpp').read_text()
    after_controller = controller.translate_unit('0002', raw_module)
    module = card.omit_driver(after_controller)
    assert 'if (c.r[4].w[0] == 4u) { ps2::at1_card_service::omit_module(c); return; }' in module
    assert 'L_00108D20:' in module
    with pytest.raises(ValueError, match='card AOT loader drift'):
        card.omit_driver(raw_module)

    raw_sdk = (raw_aot / 'unit_0094.cpp').read_text()
    sdk = card.translate_unit(raw_sdk)
    for lo, hi, name, _, _ in card.SPANS:
        body = card.span(sdk, lo, hi)
        assert 'ps2::at1_card_service::' in body
        assert 'c.pc =' not in body
        assert 'return;' in body
    assert 'unit_0094(c, 310u, depth + 1u)' in sdk
    with pytest.raises(ValueError, match='card AOT span drift'):
        card.translate_unit(raw_sdk.replace('L_00351668:\n    set32(c.r[29], c.r[29].w[0] - 64u);',
                                            'L_00351668:\n    set32(c.r[29], c.r[29].w[0] - 32u);', 1))
    for name, body in [('unit_0002.cpp', module), ('unit_0094.cpp', sdk)]:
        (tmp_path / name).write_text(body)
    build('-fsyntax-only', '-I' + str(raw_aot), tmp_path / 'unit_0002.cpp', tmp_path / 'unit_0094.cpp')

    # Execute the real authored presence, directory and completion wrappers.
    # Only unrelated dispatch entries and the graphics callback are isolated.
    raw_menu = (raw_aot / 'unit_000E.cpp').read_text()

    def selected_unit(number, source, spans):
        labels = [card.label(lo).strip().rstrip(':') for lo, _ in spans]
        switch = [re.search(r'^    case \d+u: goto ' + label + r';$', source, re.M)[0]
                  for label in labels]
        body = [card.span(source, lo, hi) for lo, hi in spans]
        return '\n'.join([f'void unit_{number}(Cpu &c, std::uint32_t entry, std::uint32_t depth) {{',
                          '    switch (entry) {', *switch, '    default: std::abort();', '    }', *body, '}'])

    menu = selected_unit('000E', raw_menu, ((0x13A504, 0x13A528), (0x13B208, 0x13B250),
                                           (0x13AE84, 0x13AF28), (0x13A60C, 0x13A654)))
    libmc2 = selected_unit('0094', sdk, ((0x351F38, 0x352068), (0x3527C8, 0x352870), (0x352870, 0x352898)))
    source = tmp_path / 'authored_card_menu.cpp'
    source.write_text('\n'.join(('#include "units.hpp"', '#include "at1_card_service.hpp"',
                                 '#include <cstdlib>', 'namespace gen { using namespace ps2;',
                                 menu, libmc2, '}', '')))
    executable = tmp_path / 'authored-card-menu'
    build_witness(executable, '-DAT1_CARD_MENU_WITNESS', '-Wno-unused-label', '-I' + str(raw_aot), source)
    env = os.environ.copy()
    env.pop('PS2_PC_DEFAULT_CARD', None)
    result = subprocess.run([executable, tmp_path / 'menu.ps2', 'blank'], env=env, capture_output=True,
                            text=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr
