"""Actual name/UI/desktop/HSE predecessors; no fresh AOT generation or GPU."""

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
from caption_fixture_source import native_packet_predecessor


@pytest.fixture(scope='module')
def predecessor():
    directory = os.environ.get('AT1_LABEL_PREDECESSOR')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not directory or not elf.is_file():
        pytest.skip('actual AT1_LABEL_PREDECESSOR audio-stage output and AT1_ELF required')
    folder = Path(directory)
    sources = {name: (folder / name).read_text()
               for name in ('unit_0001.cpp', 'unit_0005.cpp', 'unit_0006.cpp')}
    profile, _ = labels.profile()
    # Isolate this unit's complete consumer/dispatch checks; the full pipeline
    # separately admits the other stages and profile spans.
    profile = copy.deepcopy(profile)
    profile['aot_spans'] = [row for row in profile['aot_spans'] if row['unit'] in ('0001', '0005')]
    return sources, profile, elf.read_bytes()


def test_actual_packet_preserves_current_producer_bytes(predecessor):
    sources, profile, elf = predecessor
    source = sources['unit_0005.cpp']
    raw = labels.name_list_original(source, elf)
    assert labels.sha(raw.encode()) in names.REVIEWED_UNITS
    labels.validate_aot(sources, profile, elf)
    transformed = labels.instrument_packet(source, elf)
    seam = 'L_00114A04:\n'
    assert transformed.replace(seam + labels.PACKET_INSERTION, seam, 1) == source
    for marker in ('.party_panel_xyz(', '::observe_root_sprite(', '::row_rendered', '.items_target_observe('):
        assert source.count(marker) > 0
        assert transformed.count(marker) == source.count(marker)
    with pytest.raises(ValueError):
        labels.instrument_packet(transformed, elf)
    # The current wide/UI leaf API remains compatible, while production adds
    # the complete ELF-bound name/desktop authentication above.
    assert labels.instrument_packet(source) == transformed
    assert labels.sha(labels.packet_validation_body(source).encode()) == '1df2930d27dea03904d84656ae2de88a3a51adc32f9f6ccece6c31406ef61e4d'


def test_current_standalone_packet_contract_is_preserved(predecessor):
    sources, _, elf = predecessor
    source = native_packet_predecessor(labels.name_list_original(sources['unit_0005.cpp'], elf))
    transformed = labels.instrument_packet(source)
    assert transformed.replace(labels.PACKET_INSERTION, '', 1) == source
    with pytest.raises(ValueError):
        labels.instrument_packet(transformed)


@pytest.mark.parametrize('change', ('missing-ui', 'duplicate-ui', 'moved-ui',
                                  'wide-argument', 'mutating-store', 'missing-target', 'duplicate-row', 'body'))
def test_changed_actual_packet_or_owner_is_refused(predecessor, change):
    sources, profile, elf = predecessor
    source = sources['unit_0005.cpp']
    observer = '    ps2::at1_system_menu::observe_root_sprite(c, at1_system_page_binding);\n'
    assert source.count(observer) == 1
    if change == 'missing-ui':
        changed = source.replace(observer, '', 1)
    elif change == 'duplicate-ui':
        changed = source.replace(observer, observer * 2, 1)
    elif change == 'moved-ui':
        changed = source.replace('L_00114A04:\n' + observer, 'L_00114A04:\n', 1)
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
        call = next(line + '\n' for line in source.splitlines() if '.items_target_observe(c, 0x11715cu,' in line)
        changed = source.replace(call, '', 1)
    elif change == 'duplicate-row':
        call = next(line + '\n' for line in source.splitlines() if 'Seam::row_rendered,' in line)
        changed = source.replace(call, call * 2, 1)
    else:
        changed = source.replace('L_001147E8:\n', 'L_001147E8:\n    c.budget -= 1;\n', 1)
    assert changed != source
    with pytest.raises(ValueError):
        labels.validate_aot(dict(sources, **{'unit_0005.cpp': changed}), profile, elf)
    with pytest.raises(ValueError):
        labels.instrument_packet(changed, elf)


def test_actual_flush_keeps_hse_callbacks_and_legacy_body(predecessor):
    sources, profile, elf = predecessor
    source = sources['unit_0001.cpp']
    if 'at1_hse_dma_hooks' not in source:
        pytest.skip('resource/audio predecessor with the actual HSE DMA producer required')
    raw = labels.flush_validation_source(source)
    labels.validate_aot(sources, profile, elf)
    for before in (raw, source):
        transformed = labels.instrument_flush(before)
        assert transformed.count(labels.FLUSH_INSERTION) == 5
        assert transformed.count(labels.QMAP_DMA_ARM) == 3
        assert 'at1_qmap_atlas::finish_empty' not in transformed
        assert labels.inverse_flush(transformed) == before
        for call in ('flush_begin', 'flush_complete'):
            marker = 'ps2::at1_hse_dma_hooks::' + call + '(c);'
            assert transformed.count(marker) == before.count(marker)
        with pytest.raises(ValueError):
            labels.instrument_flush(transformed)


@pytest.mark.parametrize('change', ('missing-start', 'duplicate-start', 'moved-start',
                                  'missing-complete', 'duplicate-complete', 'moved-complete', 'body'))
def test_changed_actual_hse_flush_is_refused(predecessor, change):
    sources, profile, elf = predecessor
    source = sources['unit_0001.cpp']
    if 'at1_hse_dma_hooks' not in source:
        pytest.skip('resource/audio predecessor with the actual HSE DMA producer required')
    start = '    ps2::at1_hse_dma_hooks::flush_begin(c);\n'
    complete = 'ps2::at1_hse_dma_hooks::flush_complete(c); '
    assert source.count(start) == source.count(complete) == 1
    if change == 'missing-start':
        changed = source.replace(start, '', 1)
    elif change == 'duplicate-start':
        changed = source.replace(start, start * 2, 1)
    elif change == 'moved-start':
        changed = source.replace('L_0010694C:\n' + start, 'L_0010694C:\n', 1)
        changed = changed.replace('L_001069D0:\n', 'L_001069D0:\n' + start, 1)
        assert changed.count(start) == 1
    elif change == 'missing-complete':
        changed = source.replace(complete, '', 1)
    elif change == 'duplicate-complete':
        changed = source.replace(complete, complete * 2, 1)
    elif change == 'moved-complete':
        # Removal recovers the same raw bytes; only exact producer replay can
        # reject moving completion ahead of the original stack restoration.
        line = next(line for line in source.splitlines() if complete in line)
        moved = line.replace(complete, '', 1).replace('set32(c.r[29]', complete + 'set32(c.r[29]', 1)
        changed = source.replace(line, moved, 1)
        assert changed.replace(complete, '', 1) == source.replace(complete, '', 1)
    else:
        changed = source.replace('L_0010694C:\n', 'L_0010694C:\n    c.budget -= 1;\n', 1)
    assert changed != source
    with pytest.raises(ValueError):
        labels.validate_aot(dict(sources, **{'unit_0001.cpp': changed}), profile, elf)
    with pytest.raises(ValueError):
        labels.instrument_flush(changed)
