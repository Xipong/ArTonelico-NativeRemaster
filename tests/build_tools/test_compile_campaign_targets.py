"""Source-only admission and preservation of the original text segment layout."""
from copy import deepcopy
import hashlib
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import compile_campaign_targets as kit
import compile_native_text_overlay as story
import compile_native_ui_text as ui

STORY_ID = 'Event/2.evd:dialogue/5'
UI_ID = 'SLPS_256.04:ui/cstr/0090c2b0'
HASH = 'a' * 64


def targets():
    return ({'format': kit.STORY_FORMAT, 'binding': dict(story.BINDING),
             'targets': {STORY_ID: {'source_sha256': HASH, 'parts': {'2': 'Новый текст'}}}},
            {'format': kit.UI_FORMAT, 'elf_sha256': story.BINDING['elf_sha256'],
             'targets': {UI_ID: {'source_sha256': HASH, 'parts': ['', ' — ', '']}}})


def test_verify_package_refuses_stale_bytes_without_overwriting(tmp_path):
    package = tmp_path / 'ui.at1ui'
    with pytest.raises(ValueError, match='campaign package missing'):
        kit.verify_package(package, b'current')
    assert not package.exists()

    package.write_bytes(b'outdate')
    with pytest.raises(ValueError, match='stale campaign package: .*ui.at1ui'):
        kit.verify_package(package, b'current')
    assert package.read_bytes() == b'outdate'

    kit.verify_package(package, b'outdate')


def test_story_overlay_rehydrates_only_authored_text():
    stock = [{'kind': 'text', 'text': '日'}, {'kind': 'opaque_ascii', 'hex': '4352'},
             {'kind': 'text', 'text': '月'}]
    catalog = {'binding': story.BINDING, 'records': [
        {'id': STORY_ID, 'source_sha256': HASH, 'segments': stock}]}
    authored, ui_doc = targets()
    kit.validate_authored_targets(authored, ui_doc)
    result = kit.story_overlay(catalog, authored)['targets'][STORY_ID]['segments']
    assert result[:2] == stock[:2]
    assert result[2] == {'kind': 'text', 'text': 'Новый текст'}
    assert stock[2]['text'] == '月'
    for part, replacement, reason in [('1', 'Иное', 'not editable'), ('2', '月', 'unchanged original')]:
        broken = deepcopy(authored)
        broken['targets'][STORY_ID]['parts'] = {part: replacement}
        with pytest.raises(ValueError, match=reason):
            kit.story_overlay(catalog, broken)
    authored['targets'][STORY_ID]['source_sha256'] = 'b' * 64
    with pytest.raises(ValueError, match='source identity drift'):
        kit.story_overlay(catalog, authored)


@pytest.mark.parametrize('invalid', ['raw', 'leading zero', 'placeholder', 'nul', 'surrogate', 'binding'])
def test_admission_rejects_non_target_data(invalid):
    authored, ui_doc = targets()
    if invalid == 'raw':
        authored['targets'][STORY_ID]['source_hex'] = '4352'
    elif invalid == 'leading zero':
        authored['targets'][STORY_ID]['parts']['02'] = 'Текст'
    elif invalid == 'placeholder':
        ui_doc['targets'][UI_ID]['parts'][0] = '%s'
    elif invalid in ('nul', 'surrogate'):
        authored['targets'][STORY_ID]['parts']['2'] = '\x00' if invalid == 'nul' else '\ud800'
    else:
        authored['binding']['rpk_sha256'] = HASH
    with pytest.raises(ValueError):
        kit.validate_authored_targets(authored, ui_doc)


def test_pickup_template_allowlist_is_exact():
    assert ui.template_slots(0x90c2b0, ['%s', '%s']) == 2
    assert ui.template_slots(0x90c2d0, ['%s']) == 1
    for offset, tokens in [(0x90c2b0, ['%s']), (0x90c2d0, []), (0x90c2b1, ['%s', '%s'])]:
        with pytest.raises(ValueError, match='unbound UI printf template'):
            ui.template_slots(offset, tokens)


def literal(source, parts):
    raw = source.encode('cp932') + b'\0'
    return raw, {'candidates': [{'source_sha256': hashlib.sha256(raw).hexdigest(),
                                'source_size': len(raw)}], 'parts': parts}


def test_observed_literal_resolution_is_whole_aligned_and_unambiguous():
    raw, target = literal('装備を外す', ['Снять'])
    labels = {'equipment.remove': target}
    data = bytearray(192)
    # The same byte sequence in a longer string, a non-data range, and at
    # an unaligned address must not become a C-string replacement.
    data[8:8+len(raw)+4] = b'abcd' + raw
    data[32:32+len(raw)] = raw
    data[65:65+len(raw)] = raw
    data[88:88+len(raw)] = raw
    data = bytes(data)
    key = 'SLPS_256.04:ui/cstr/00000058'
    additions, report = kit.discover_observed_literals(data, [(0, 32), (64, 192)], labels, {})
    assert additions == {key: {'source_sha256': kit.sha(raw), 'parts': ['Снять']}}
    assert report == [{'id': 'equipment.remove', 'found': ['00000058'],
                       'status': 'bound', 'offset': '00000058'}]
    # A distinct whole copy is ambiguous unless an existing independent
    # offset target proves which copy is already covered.
    duplicate = bytearray(data)
    duplicate[120:120+len(raw)] = raw
    duplicate = bytes(duplicate)
    additions, report = kit.discover_observed_literals(duplicate, [(64, 192)], labels, {})
    assert additions == {} and report[0]['status'] == 'ambiguous'
    existing = {key: {'source_sha256': kit.sha(raw), 'parts': ['Снять предмет']}}
    additions, report = kit.discover_observed_literals(duplicate, [(64, 192)], labels, existing)
    assert set(additions) == {'SLPS_256.04:ui/cstr/00000078'}
    assert existing[key]['parts'] == ['Снять предмет']
    additions, report = kit.discover_observed_literals(data, [(64, 192)], labels, existing)
    assert additions == {} and report[0]['status'] == 'already_bound'
    additions, report = kit.discover_observed_literals(data, [(0, 32)], labels, {})
    assert additions == {} and report[0]['status'] == 'missing'


def test_observed_literal_measures_protected_icon_parts_before_admission():
    raw, target = literal('装備選択IM06　決定IM00　戻るIM01',
                          ['Снаряжение', '　ОК', '　Назад', ''])
    data = b'\0'*16 + raw + b'\0'*16
    labels = {'equipment.choose_item': target}
    additions, report = kit.discover_observed_literals(data, [(0, len(data))], labels, {})
    assert report[0]['status'] == 'bound'
    assert additions['SLPS_256.04:ui/cstr/00000010']['parts'] == target['parts']
    broken = deepcopy(labels)
    broken['equipment.choose_item']['parts'] = ['Снаряжение']
    additions, report = kit.discover_observed_literals(data, [(0, len(data))], broken, {})
    assert additions == {} and report[0]['status'] == 'control_mismatch'
    broken['equipment.choose_item']['parts'] = ['СнаряжениеIM00']
    with pytest.raises(ValueError, match='invalid observed literal or target parts'):
        kit.discover_observed_literals(data, [(0, len(data))], broken, {})


def test_observed_literals_compile_only_under_pinned_elf_identity(monkeypatch):
    raw, target = literal('装備選択IM06　決定IM00　戻るIM01',
                          ['Снаряжение', '　ОК', '　Назад', ''])
    # Invented ELF32 with a mapped executable and read-only data section;
    # both contain the same literal. Only the latter is a source candidate.
    data = bytearray(1024)
    data[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<I', data, 28, 52)  # program header offset
    struct.pack_into('<I', data, 32, 128)  # section header offset
    struct.pack_into('<4H', data, 42, 32, 1, 40, 3)
    struct.pack_into('<8I', data, 52, 1, 0, 0x100000, 0, len(data), len(data), 7, 4)
    struct.pack_into('<10I', data, 168, 0, 1, 6, 0x100140, 320, 128, 0, 0, 4, 0)
    struct.pack_into('<10I', data, 208, 0, 1, 2, 0x100200, 512, 512, 0, 0, 4, 0)
    data[320:320+len(raw)] = raw
    data[512:512+len(raw)] = raw
    stock = '武器'.encode('cp932') + b'\0'
    data[608:608+len(stock)] = stock
    data = bytes(data)
    pinned = kit.sha(data)
    monkeypatch.setitem(story.BINDING, 'elf_sha256', pinned)
    assert list(kit.static_string_sections(data)) == [(512, 1024)]
    authored = {'format': kit.UI_FORMAT, 'elf_sha256': pinned,
                'targets': {'SLPS_256.04:ui/cstr/00000260':
                            {'source_sha256': kit.sha(stock), 'parts': ['Оружие']}},
                'observed_literals': {'equipment.choose_item': target}}
    report = []
    catalog = kit.ui_catalog(data, authored, observed_report=report)
    assert kit.ui_catalog(data, authored) == catalog  # diagnostics must not change the package
    assert report[0]['status'] == 'bound' and report[0]['offset'] == '00000200'
    assert len(catalog['records']) == 2
    discovered = catalog['records'][1]
    assert discovered['source_hex'] == raw.hex()
    assert ui.tokens(discovered['ru']) == ['IM06', 'IM00', 'IM01']
    # Synthetic face: only the original shared spaces needed by this fixture.
    monkeypatch.setattr(ui, 'font_pairs', lambda _: {b'\x81\x40'})
    package, summary = ui.compile_package(data, catalog)
    assert summary['count'] == 2 and package.startswith(ui.MAGIC + bytes.fromhex(pinned))
    with pytest.raises(ValueError, match='retail ELF binding drift'):
        kit.ui_catalog(data[:-1] + b'\xff', authored, observed_report=[])
    # A stripped section table or a data section outside PT_LOAD must leave
    # explicit rows intact instead of breaking a previously valid build.
    for kind in ('stripped', 'unmapped'):
        unavailable = bytearray(data)
        if kind == 'stripped':
            struct.pack_into('<I', unavailable, 32, 0)
        else:
            struct.pack_into('<I', unavailable, 208+12, 0x200000)
        unavailable = bytes(unavailable)
        unavailable_hash = kit.sha(unavailable)
        monkeypatch.setitem(story.BINDING, 'elf_sha256', unavailable_hash)
        authored['elf_sha256'] = unavailable_hash
        refused = []
        catalog = kit.ui_catalog(unavailable, authored, observed_report=refused)
        assert len(catalog['records']) == 1 and refused[0]['status'] == 'unavailable'
        _, summary = ui.compile_package(unavailable, catalog)
        assert summary['count'] == 1
