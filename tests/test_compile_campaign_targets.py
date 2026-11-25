"""Source-only admission and preservation of the original text segment layout."""
from copy import deepcopy
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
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
