"""Actual name/UI/desktop/HSE compilation prefix; no GPU or game execution."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import copy
import os

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_texture_label_units as labels
import instrument_name_text_units as names
import instrument_widescreen_units as wide
from native_compilation_fixture import compilation, assert_raw_mutations_rejected
from ui_source_oracle import observer_prefix


@pytest.fixture(scope='module')
def predecessor():
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    product=compilation('authored_effect',elf=elf)
    sources = {name: product.files[name].decode()
               for name in ('unit_0001.cpp', 'unit_0005.cpp', 'unit_0006.cpp')}
    profile, _ = labels.profile()
    # Isolate this unit's complete consumer/dispatch checks; the full pipeline
    # separately admits the other stages and profile spans.
    profile = copy.deepcopy(profile)
    profile['aot_spans'] = [row for row in profile['aot_spans'] if row['unit'] in ('0001', '0005')]
    return sources, profile, elf.read_bytes(), product


def test_composed_caption_binding_authenticates_current_sources(predecessor):
    sources, profile, elf, product = predecessor
    assert labels.sha(product.original['unit_0005.cpp']) in names.REVIEWED_UNITS
    labels.validate_aot(sources, profile, elf)
    already = dict(sources)
    already[labels.UNIT] = '#include "at1_texture_labels.hpp"\n' + already[labels.UNIT]
    with pytest.raises(ValueError):
        labels.validate_aot(already, profile, elf)


@pytest.mark.parametrize('change', ('missing-ui', 'duplicate-ui', 'moved-ui',
                                  'wide-argument', 'mutating-store', 'missing-target', 'duplicate-row', 'body'))
def test_changed_actual_packet_or_owner_is_refused(predecessor, change, tmp_path):
    sources, _, _, product = predecessor
    source = sources['unit_0005.cpp']
    observer = observer_prefix(0x1163e4, product.files, product.original)
    assert source.count(observer) == 1
    if change == 'missing-ui':
        changed = source.replace(observer, '', 1)
    elif change == 'duplicate-ui':
        changed = source.replace(observer, observer * 2, 1)
    elif change == 'moved-ui':
        changed = source.replace('L_001163E4:\n' + observer, 'L_001163E4:\n', 1)
        changed = changed.replace('L_001147E8:\n', 'L_001147E8:\n' + observer, 1)
        assert changed.count(observer) == 1
    elif change == 'wide-argument':
        old = 'ps2::at1_widescreen::session().party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'
        assert old in source
        changed = source.replace(old, old.replace('c.r[17]', 'c.r[16]'), 1)
    elif change == 'mutating-store':
        store = '    st64((c.r[13].w[0] + 48u), c.r[14].d[0]);\n'
        expression = wide.SESSION + '.party_panel_xyz(c, c.r[17].w[0], c.r[14].d[0])'
        current = wide.observed_store(store, expression)
        assert source.count(current) == 1
        changed = source.replace(current, store.replace('c.r[14].d[0]', expression), 1)
    elif change == 'missing-target':
        call = observer_prefix(0x11715c, product.files, product.original)
        assert '.items_target_observe(' in call
        assert source.count(call) == 1
        changed = source.replace(call, '', 1)
    elif change == 'duplicate-row':
        call = next(line + '\n' for line in source.splitlines() if 'Seam::row_rendered,' in line)
        changed = source.replace(call, call * 2, 1)
    else:
        changed = source.replace('L_001147E8:\n', 'L_001147E8:\n    c.budget -= 1;\n', 1)
    assert changed != source
    assert_raw_mutations_rejected(tmp_path,[('unit_0005.cpp',changed.encode())],raw=product.origin)
