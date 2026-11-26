"""The inventory must follow the retail lifecycle, including control commands."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from hse_effect_inventory import inventory, markdown


@pytest.fixture
def retail():
    elf = os.getenv('AT1_ELF')
    generated = os.getenv('AT1_SYSTEM_MENU_GENERATED') or os.getenv('AT1_GENERATED')
    if not elf or not generated:
        pytest.skip('requires pinned JP ELF and intact generated-raw AOT')
    return Path(elf).read_bytes(), Path(generated)


def test_inventory_covers_all_three_actual_dispatch_tables(retail):
    elf, generated = retail
    result = inventory(elf, generated)
    assert [row['mode'] for row in result['modes']] == list(range(38))
    assert {entry['count'] for entry in result['dispatchers'].values()} == {38}
    rows = {row['mode']: row for row in result['modes']}
    # These modes are accepted by the *same* source wave call. Keeping their
    # different lifecycle entries catches the mistaken claim that identical
    # rasterization makes their simulation/initialization interchangeable.
    waves = [rows[n] for n in (3, 12, 17, 18, 21)]
    assert len({row['initialize_entry'] for row in waves}) == 5
    assert len({row['render_entry'] for row in waves}) == 1
    assert all(row['render_calls'][0]['target'] == '0x0017e5f0' for row in waves)
    assert all(row['wave_axis_argument'] == 1 for row in waves)
    assert all(rows[n]['wave_axis_argument'] == 0 for n in (4, 19, 20))
    assert rows[10]['wave_condition'] == 'uint32(effect+24) < 2'
    assert {call['target'] for call in rows[10]['render_calls']} == {'0x0017e5f0', '0x0017e110'}
    # 22..32 change the active effect rather than defining eleven empty
    # effects. They have distinct real init entries and restore the old mode.
    commands = [row for row in rows.values() if row['kind'] == 'control']
    assert [row['mode'] for row in commands] == list(range(22, 33))
    assert len({row['initialize_entry'] for row in commands}) == 11
    assert len({row['update_entry'] for row in commands}) == 1
    assert all(row['restores_previous_mode'] and not row['render_calls'] for row in commands)
    assert sum(row['kind'] == 'effect' for row in rows.values()) == 27
    assert rows[36]['render_calls'][0]['target'] == '0x0017f084'
    assert rows[37]['render_calls'][0]['target'] == '0x0017f050'
    rendered = markdown(result).splitlines()
    assert len(rendered) == 40
    assert len({line.split('|')[1].strip() for line in rendered[2:]}) == 38
    document = (ROOT / 'docs/rendering/hse/effect-mode-inventory.md').read_text(encoding='utf-8')
    assert markdown(result).strip() in document


def test_inventory_refuses_source_and_table_drift(retail, tmp_path):
    elf, generated = retail
    # A changed dispatch table is not a new supported mode family. Every
    # byte of the executable is bound before any classification is emitted.
    for address in (0x9A0B88, 0x9A0C20, 0x9A0CB8):
        corrupted = bytearray(elf)
        corrupted[address - 0xFF000] ^= 4
        with pytest.raises(ValueError, match='unsupported effect-source ELF'):
            inventory(bytes(corrupted), generated)
    source = tmp_path / 'generated'
    source.mkdir()
    for name in ('unit_001E.cpp', 'unit_001F.cpp'):
        shutil.copyfile(generated / name, source / name)
    dispatch = source / 'unit_001F.cpp'
    before = dispatch.read_bytes()
    # Keep labels intact but change the actual wave call. A label-presence
    # scanner alone would incorrectly accept this transformed predecessor.
    after = before.replace(b'else { c.pc = 0x0017E5F0u;', b'else { c.pc = 0x0017E110u;', 1)
    assert after != before
    dispatch.write_bytes(after)
    with pytest.raises(ValueError, match='intact raw AOT'):
        inventory(elf, source)
    dispatch.write_bytes(before)
    assert inventory(elf, source) == inventory(elf, generated)


def test_native_wave_dispatch_matches_retail_modes_and_unsigned_subtypes(retail, tmp_path):
    """Compare the native selector with decoded source routes, not a copied table."""
    elf, generated = retail
    rows = {row['mode']: row for row in inventory(elf, generated)['modes']}
    source = tmp_path / 'wave_dispatch.cpp'
    source.write_text('''#include "at1/effect_wave_modes.hpp"
#include <cstdint>
#include <iostream>
int main() {
    using namespace at1::effect_recipe;
    std::uint32_t mode{}, subtype{};
    while (std::cin >> mode >> subtype) {
        const auto route=wave_route(mode,subtype);
        std::cout << (route==WaveRoute::horizontal ? 1 : route==WaveRoute::vertical ? 0 : -1) << '\\n';
    }
}
''', encoding='ascii')
    binary = tmp_path / 'wave_dispatch'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2',
                    '-Wall', '-Wextra', '-Werror',
                    '-I', ROOT / 'upstream/runtime/engine/include', source, '-o', binary],
                   check=True, timeout=60)
    modes = [*rows, 38, 255, 0x7fffffff, 0xffffffff]
    cases = [(mode, subtype) for mode in modes for subtype in (0, 1, 2, 0x7fffffff, 0xffffffff)]
    result = subprocess.run([binary], input=''.join(f'{m} {s}\n' for m, s in cases),
                            text=True, capture_output=True, check=True, timeout=10)
    actual = list(map(int, result.stdout.splitlines()))
    expected = []
    for mode, subtype in cases:
        row = rows.get(mode, {})
        axis = row.get('wave_axis_argument', -1)
        if row.get('wave_condition') and subtype >= 2:
            axis = -1
        expected.append(axis)
    assert actual == expected
