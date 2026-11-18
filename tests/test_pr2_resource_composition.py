"""Pinned retail subtransform regressions; not a whole-game or 13-stage build."""
import os
from pathlib import Path
import sys
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_pointer_units as pointer
import instrument_recipe_pointer_units as recipe
import instrument_battle_pointer_units as battle
import instrument_scene_units as scene
import instrument_ui_text_units as ui
import instrument_name_text_units as names
import instrument_texture_label_units as labels
import instrument_widescreen_units as wide
import instrument_text_units as text
import instrument_hse_dma_units as dma


@pytest.fixture(scope='module')
def raw():
    folder = os.environ.get('AT1_COMPOSITION_RAW')
    if not folder:
        pytest.skip('private pinned retail AOT not supplied')
    return {p.name: p.read_bytes() for p in Path(folder).glob('unit_*.cpp')}


def test_selector_inverse_replays_complete_recipe_and_battle(raw):
    original = raw['unit_0007.cpp'].decode()
    # Exact pointer selector adapter; desktop_original authenticates the entire
    # resulting unit against its original pin and byte-identical forward form.
    replacement = f'    set32(c.r[15], {pointer.DESKTOP_SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, ld32((c.r[15].w[0] - 5584u))));\n'
    source = pointer.DESKTOP_INCLUDE + original.replace(
        pointer.READ_PREFIX + pointer.READ + pointer.AND,
        pointer.READ_PREFIX + replacement + pointer.AND, 1)
    assert recipe.desktop_original('unit_0007.cpp', source) == original
    source = recipe.transform_unit('unit_0007.cpp', source, desktop_modal=True)
    assert recipe.desktop_selector_original(source) == original
    final = battle.transform_unit('unit_0007.cpp', source)
    assert battle.selector_predecessor(final) == source
    assert ui.page_selector_original(final) == original
    for bad in (final + '// foreign\n',
                final.replace('::scoped_ring_read(c,', '::scoped_ring_read(d,', 1),
                final.replace('.shop_quantity_pressed(c,', '.shop_quantity_pressed(d,', 1)):
        assert bad != final
        with pytest.raises(ValueError): ui.page_selector_original(bad)


def test_sprite_capture_retains_exact_battle_callback(raw):
    original = raw['unit_000A.cpp'].decode()
    source = battle.transform_unit('unit_000A.cpp', original)
    final = scene.instrument_sprite_capture(source, 'unit_000A.cpp')
    assert scene.inverse_sprite_capture(final) == source
    assert final.count('::Seam::body_drawn') == 1
    for bad in (source + '// foreign\n', source.replace('::Seam::body_drawn', '::Seam::target_draw_end', 1), source.removeprefix(battle.INCLUDE)):
        with pytest.raises(ValueError): scene.instrument_sprite_capture(bad, 'unit_000A.cpp')


def test_actual_text_wide_recipe_ui_caption_subtransforms(raw, tmp_path):
    elf = os.environ.get('AT1_ELF')
    if not elf: pytest.skip('private original ELF not supplied')
    source, output = tmp_path / 'raw', tmp_path / 'text'
    source.mkdir()
    for name, data in raw.items():
        if name in wide.COMPOSITION_UNITS or any(f'L_{pc:08X}:'.encode() in data for pc in text.HOOKS):
            (source / name).write_bytes(data)
    raw_root = Path(os.environ['AT1_COMPOSITION_RAW'])
    (source / 'units.hpp').write_bytes((raw_root / 'units.hpp').read_bytes())
    text.instrument(source, output, Path(elf), text.snapshot(source, Path(elf)))
    transformed, _ = wide.composition_transform({p.name: p.read_bytes() for p in output.glob('*.cpp')}, True)
    row = recipe.transform_unit('unit_0005.cpp', transformed['unit_0005.cpp'].decode(), desktop_modal=True)
    assert recipe.desktop_row_original(row) == raw['unit_0005.cpp'].decode()
    assert names.reviewed_predecessor(row)
    ui_row = ui.instrument_native_list(row)
    final = labels.instrument_packet(ui_row)
    assert final.replace(labels.PACKET_INSERTION, '', 1) == ui_row
    assert labels.sha(labels.packet_validation_body(ui_row).encode()) == '1df2930d27dea03904d84656ae2de88a3a51adc32f9f6ccece6c31406ef61e4d'
    for bad in (row + '// foreign\n', row.replace('::Seam::row_rendered', '::Seam::list_rendered', 1)):
        assert not names.reviewed_predecessor(bad)
    for bad in (ui_row.replace(ui.root_sprite_insertion(), '', 1), ui_row.replace('.party_panel_xyz(c, c.r[17]', '.party_panel_xyz(c, c.r[16]', 1)):
        assert bad != ui_row
        with pytest.raises(ValueError): labels.instrument_packet(bad)


def test_caption_flush_preserves_current_hse_dma(raw):
    source = dma.instrument(raw['unit_0001.cpp'].decode(), 'unit_0001.cpp')
    final = labels.instrument_flush(source)
    restored = final.removeprefix('#include "at1_native_packets.hpp"\n')
    for pc in (0x106320, 0x1068c0, 0x1069d0, 0x106a90, 0x106bf4):
        anchor = f'L_{pc:08X}:\n'
        assert restored.count(anchor + labels.FLUSH_INSERTION) == 1
        restored = restored.replace(anchor + labels.FLUSH_INSERTION, anchor, 1)
    assert restored == source
    assert final.count('::flush_begin(c);') == final.count('::flush_complete(c);') == 1
    with pytest.raises(ValueError):
        labels.instrument_flush(source.replace('::flush_complete(c);', '::flush_begin(c);', 1))
