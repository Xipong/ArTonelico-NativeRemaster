"""Recipe and widescreen transforms compose on the same retail menu data."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_recipe_pointer_units as recipe
import instrument_widescreen_units as wide


def test_recipe_can_restore_a_widescreen_predecessor(desktop_text_inputs):
    _, folder = desktop_text_inputs
    files = {name: (folder / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    name = 'unit_0005.cpp'
    changed, _ = wide.composition_transform(files, apply=True)
    raw, predecessor = files[name].decode(), changed[name].decode()
    assert recipe.desktop_original(name, predecessor) == raw
    assert wide.composition_original(name, predecessor) == raw
    row = recipe.transform_unit(name, predecessor, desktop_modal=True)
    assert recipe.desktop_row_original(row) == raw
    assert recipe.transform_unit(name, predecessor, desktop_modal=True) == row
