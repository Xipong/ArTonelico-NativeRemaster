"""Pinned retail subtransform regressions; not a whole-game or 13-stage build."""
import os
from pathlib import Path
import sys
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_recipe_pointer_units as recipe
import instrument_ui_text_units as ui
import instrument_name_text_units as names
import instrument_texture_label_units as labels
import instrument_widescreen_units as wide
import instrument_text_units as text
import instrument_hse_dma_units as dma


@pytest.fixture(scope='module')
def raw():
    folder = os.environ.get('AT1_COMPOSITION_RAW') or os.environ.get('AT1_GENERATED')
    if not folder:
        pytest.skip('source-pinned retail AOT not supplied')
    return {p.name: p.read_bytes() for p in Path(folder).glob('unit_*.cpp')}


def test_actual_text_wide_recipe_ui_caption_subtransforms(raw, tmp_path):
    elf = os.environ.get('AT1_ELF')
    if not elf: pytest.skip('private original ELF not supplied')
    source, output = tmp_path / 'raw', tmp_path / 'text'
    source.mkdir()
    for name, data in raw.items():
        if name in wide.COMPOSITION_UNITS or any(f'L_{pc:08X}:'.encode() in data for pc in text.HOOKS):
            (source / name).write_bytes(data)
    raw_root = Path(os.environ.get('AT1_COMPOSITION_RAW') or os.environ['AT1_GENERATED'])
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
    restored = final
    for pc in (0x106320, 0x1068c0, 0x1069d0, 0x106a90, 0x106bf4):
        anchor = f'L_{pc:08X}:\n'
        assert restored.count(anchor + labels.FLUSH_INSERTION) == 1
    assert labels.inverse_flush(restored) == source
    assert final.count('::flush_begin(c);') == final.count('::flush_complete(c);') == 1
    with pytest.raises(ValueError):
        labels.instrument_flush(source.replace('::flush_complete(c);', '::flush_begin(c);', 1))
