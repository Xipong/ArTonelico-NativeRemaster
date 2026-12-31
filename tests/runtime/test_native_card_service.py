import hashlib
import os
from pathlib import Path
import subprocess
import zipfile

import pytest
from native_fixture_build import runtime_core, core_includes

from aot_slices import unit_source
from native_compilation_fixture import compilation
from aot_stage import source_block

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
INCLUDES = (
    ROOT / 'native', RUNTIME / 'runtime/include', RUNTIME / 'runtime/src',
    RUNTIME / 'engine/include', RUNTIME / 'host', *core_includes(),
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
        '-DPS2_SAVE_FILES_TEST', *extra,
        ROOT / 'tests/runtime/native_card_service_cpu.cpp', ROOT / 'native/at1_card_service.cpp',
        runtime_core() / 'runtime/src/iop/card_filesystem.cpp', runtime_core() / 'runtime/src/iop/sio2.cpp',
        ROOT / 'native/at1_native_controller.cpp', runtime_core() / 'runtime/src/os.cpp', '-o', result,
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
    result = subprocess.run([executable, tmp_path / 'menu.ps2', 'blank'], env=env, capture_output=True,
                            text=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr


def test_campaign_time_survives_ordinary_save_load(raw_aot, tmp_path):
    """The slot preview uses whole seconds. GAMEFILE must retain fractional seconds too."""
    from native_compilation_fixture import planned_sources
    from story_admission_source import run_fixture, save_regions, source

    elf = Path(os.environ['AT1_ELF'])
    clock = planned_sources(raw_aot, elf, ('screen',))['unit_000E.cpp']
    party = (raw_aot / 'unit_0021.cpp').read_text()
    cpp = '#include "at1_game_cadence.hpp"\n' + source(raw_aot, extra_regions={
        **save_regions(raw_aot),
        0x30cc18: ('build_index', (raw_aot / 'unit_0083.cpp').read_text(), 0x30cd7c),
        0x198694: ('phase', (raw_aot / 'unit_0026.cpp').read_text(), 0x1986c0),
        0x186dbc: ('party_member', party, 0x186dec),
        0x186dec: ('party_size', party, 0x186e24),
        0x13a124: ('new_game', clock, 0x13a12c),
        0x13a12c: ('tick', clock, 0x13a150),
        0x13a150: ('seconds', clock, 0x13a170),
        0x13a170: ('ticks', clock, 0x13a178),
    })
    cpp += r"""
int main(int argc, char **argv) {
    check(argc == 2, "ELF path required");
    load_story_elf(argv[1]);
    constexpr unsigned gp = 0xa7ea70, table = 0x58ed58, buffer = 0x1a00000;
    const unsigned index = ld32(table + 3*12), play_time = ld32(table + 4*12);
    check(play_time == gp-17088 && ld32(table + 4*12+4) == 4, "PlayTime descriptor");
    unsigned size = 0;
    for (unsigned i = 0; i < 38; ++i) size += ld32(table + 12*i + 4);
    Cpu c{};
    c.r[28].w[0] = gp;
    c.r[29].w[0] = 0x1850000;
    c.budget = 10000000;
    st32(gp-30744, size);
    const auto reload = [&] {
        c.r[4].w[0] = buffer;
        c.r[5].w[0] = size;
        read_save(c, 0);
        check(c.r[2].w[0] == 0, "retail save checksum and load");
    };
    // Prepare an ordinary slot. The preview can precede the actual write.
    st32(index+20, 1);
    st32(play_time, 178);
    write_save(c, 0);
    new_game(c, 0);
    tick(c, 0);
    reload();
    ticks(c, 0);
    check(c.r[2].w[0] == 178, "load continued the session timer instead of PlayTime");
    tick(c, 0);
    tick(c, 0);
    build_index(c, 0);
    check(ld32(index+20) == 3, "new slot preview dropped carried ticks");
    tick(c, 0);
    write_save(c, 0);
    new_game(c, 0);
    check(ld32(play_time) == 0, "new game retained PlayTime");
    reload();
    ticks(c, 0);
    check(c.r[2].w[0] == 181 && ld32(index+20) == 3, "resave lost tick precision");
    st32(play_time, 0x0cdfe5c3);
    tick(c, 0);
    tick(c, 0);
    check(ld32(play_time) == 0x0cdfe5c4, "retail play time limit");
}
"""
    run_fixture(tmp_path, cpp, elf)
