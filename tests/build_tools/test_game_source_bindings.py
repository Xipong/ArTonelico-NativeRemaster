"""Inspect an actual menu and apply both UI instrumentation stages through their CLIs."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
sys.path.insert(0, str(ROOT / 'tools'))
RETAIL_ELF = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))


def command(name, *args):
    return subprocess.run([sys.executable, '-B', ROOT / 'tools' / name, *args],
                          capture_output=True, text=True)


def test_menu_inspector_reads_retail_labels_and_refuses_changed_elf(tmp_path):
    if not RETAIL_ELF.is_file():
        pytest.skip('requires the retail ELF')
    output = tmp_path / 'menu.json'
    result = command('inspect_game_menu.py', '--elf', RETAIL_ELF, '--output', output)
    assert result.returncode == 0, result.stderr
    labels = json.loads(output.read_text(encoding='utf-8'))['main_menu_labels']
    assert any(row['text_cp932'] == 'システム' for row in labels)
    damaged = bytearray(RETAIL_ELF.read_bytes())
    damaged[-1] ^= 1
    elf = tmp_path / 'changed.elf'
    elf.write_bytes(damaged)
    refused = tmp_path / 'refused.json'
    assert command('inspect_game_menu.py', '--elf', elf, '--output', refused).returncode != 0
    assert not refused.exists()


def test_bound_text_stages_apply_and_refuse_stale_input(tmp_path):
    if not RETAIL_ELF.is_file():
        pytest.skip('requires the retail ELF')
    import game_source_bindings as bindings
    import instrument_text_units as text
    import instrument_ui_text_units as ui

    if generated := os.environ.get('AT1_GENERATED'):
        raw = Path(generated)
    else:
        from run_portable import generate_aot
        compiler = shutil.which(os.environ.get('CXX', 'c++'))
        if not compiler:
            pytest.skip('requires a C++ translator or AT1_GENERATED')
        receipt = generate_aot(tmp_path / 'aot', compiler, RETAIL_ELF)
        assert receipt['status'] == 'passed', receipt
        raw = tmp_path / 'aot/generated-raw'
    # Stage only the units read by these two production transforms; keep
    # their actual instruction bodies, dispatch tables and delegated hooks.
    subset = tmp_path / 'raw'
    subset.mkdir()
    units = {span['unit'] for span in bindings.load_profile().menu_evidence['source_spans']}
    units.add('0008')  # nine-slice meter consumer
    units.add('0085')  # recipe message producer
    units.add(Path(ui.ATTACK_CAPTION_UNIT).stem.removeprefix('unit_'))
    units.add(Path(ui.CRAFTING_HEADING_UNIT).stem.removeprefix('unit_'))
    units.add(Path(ui.SAVE_LOCATION_UNIT).stem.removeprefix('unit_'))
    for pins in (ui.ITEM_NAMES_AOT, ui.DIALOGUE_AOT, ui.HELP_AOT, ui.PICKUP_PINS, ui.BATTLE_NUMBER_AOT):
        units.update(unit for unit, *_ in pins)
    units.update(f'{(pc - 0x100000) // 0x4000:04X}' for pc in text.HOOKS)
    for name in ['units.hpp', *(f'unit_{unit}.cpp' for unit in sorted(units))]:
        shutil.copyfile(raw / name, subset / name)
    source = subset
    for stage in ('text', 'ui_text'):
        script = f'instrument_{stage}_units.py'
        binding = tmp_path / f'{stage}.json'
        output = tmp_path / stage
        args = ['--input', source, '--elf', RETAIL_ELF, '--binding', binding]
        result = command(script, 'snapshot', *args)
        assert result.returncode == 0, result.stderr
        result = command(script, 'apply', *args, '--output', output)
        assert result.returncode == 0, result.stderr
        changed = [unit for unit in source.glob('unit_*.cpp')
                   if unit.read_bytes() != (output / unit.name).read_bytes()]
        assert changed
        if stage == 'ui_text':
            with changed[0].open('ab') as stale:
                stale.write(b'\n')
            refused = tmp_path / 'refused'
            assert command(script, 'apply', *args, '--output', refused).returncode != 0
            assert not refused.exists()
        source = output
