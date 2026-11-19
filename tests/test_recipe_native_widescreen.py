"""Exact recipe composition around native observers, using invented AOT input.

Only the synthetic complete-unit identities are rebound inside the test. The
production source pins and canonical inverse/replay admission stay unchanged.
"""
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_recipe_pointer_units as recipe
import instrument_widescreen_units as wide
from test_widescreen_instrumentation import put_sources


def test_recipe_roundtrip_retains_original_stores_and_native_observers(tmp_path, monkeypatch):
    folder = put_sources(tmp_path / 'invented')
    files = {name: (folder / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    name = 'unit_0005.cpp'
    files[name] += b'L_00117E68:\n    // invented row boundary\nL_0011715C:\n'
    monkeypatch.setattr(wide, 'COMPOSITION_UNITS', {n: wide.sha(raw) for n, raw in files.items()})
    monkeypatch.setitem(recipe.UNIT_SHA256, name, recipe.sha(files[name]))
    changed, _ = wide.composition_transform(files, apply=True)
    raw, predecessor = files[name].decode(), changed[name].decode()
    assert recipe.desktop_original(name, predecessor) == raw
    assert wide.composition_original(name, predecessor) == raw
    row = recipe.transform_unit(name, predecessor, desktop_modal=True)
    assert recipe.desktop_row_original(row) == raw
    assert recipe.transform_unit(name, predecessor, desktop_modal=True) == row

    _, _, _, _, base, offset, expression = next(site for site in wide.VALUE_SITES if site[1] == '0005')
    store = f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
    observed = wide.observed_store(store, wide.SESSION + '.' + expression)
    observer = observed[len(store):]
    stamped = wide.hud_value_store(store, expression, base, offset)
    stamp = stamped[len(observed):]
    assert stamp and predecessor.count(stamped) == row.count(stamped) == 1
    assert predecessor.count(observed) == 1 and row.count(observed) == 1
    # Missing, duplicated, moved or altered observations must not authenticate;
    # returning to the former mutating store is also a different producer.
    for bad in (
            predecessor.removeprefix(wide.INCLUDE),
            predecessor.replace(observed, store, 1),
            predecessor.replace(observed, observed + observer, 1),
            predecessor.replace(observed, observer + store, 1),
            predecessor.replace(observed, observed.replace('c.r[17]', 'c.r[16]'), 1),
            predecessor.replace(observed, observed.replace(store, store.replace('c.r[14]', 'c.r[15]')), 1),
            predecessor.replace(observed, store.replace('c.r[14].d[0]', wide.SESSION + '.' + expression), 1),
            predecessor.replace(stamped, observed, 1),
            predecessor.replace(stamped, stamped + stamp, 1),
            predecessor.replace(stamped, stamp + observed, 1),
            predecessor.replace(stamp, stamp.replace('c.r[13]', 'c.r[12]'), 1),
            predecessor.replace(stamp, stamp.replace('c.r[14]', 'c.r[15]'), 1),
            predecessor + '// unrelated complete-unit drift\n'):
        assert bad != predecessor
        with pytest.raises(ValueError):
            recipe.desktop_original(name, bad)
        with pytest.raises(ValueError):
            recipe.transform_unit(name, bad, desktop_modal=True)
