#!/usr/bin/env python3
"""Build AT1RU04/AT1UI01 from authored targets and the user's exact Japanese retail."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re

import artonelico_resources as resources
import compile_native_text_overlay as story
import compile_native_ui_text as ui

STORY_FORMAT = 'at1-campaign-story-targets-v1'
UI_FORMAT = 'at1-campaign-ui-targets-v1'
HEX64 = re.compile(r'[0-9a-f]{64}')
STORY_ID = re.compile(r'Event/(?:0|[1-9][0-9]*)\.evd:(?:dialogue/(?:0|[1-9][0-9]*)|choice/(?:0|[1-9][0-9]*)/(?:0|[1-9][0-9]*))')
UI_ID = re.compile(r'SLPS_256\.04:ui/cstr/([0-9a-f]{8})')
PART = re.compile(r'0|[1-9][0-9]{0,3}')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def _text(value):
    return isinstance(value, str) and not any(
        ord(c) < 32 or 127 <= ord(c) <= 159 or 0xd800 <= ord(c) <= 0xdfff for c in value)


def _target_row(key, row):
    story.exact_keys(row, ('source_sha256', 'parts'), key)
    if not isinstance(row['source_sha256'], str) or not HEX64.fullmatch(row['source_sha256']):
        raise ValueError(f'{key}: invalid source hash')
    return row['parts']


def validate_authored_targets(story_doc, ui_doc):
    """Validate the SOURCE-safe schema before reading any retail bytes."""
    story.exact_keys(story_doc, ('format', 'binding', 'targets'), 'story targets')
    if story_doc['format'] != STORY_FORMAT or story_doc['binding'] != story.BINDING:
        raise ValueError('story target format or retail binding drift')
    if not isinstance(story_doc['targets'], dict) or not 0 < len(story_doc['targets']) <= story.MAX_V4_TARGETS:
        raise ValueError('story target map/count bound')
    for key, row in story_doc['targets'].items():
        parts = _target_row(key, row)
        if (not STORY_ID.fullmatch(key) or not isinstance(parts, dict) or
                any(not PART.fullmatch(index) or not _text(value) for index, value in parts.items())):
            raise ValueError(f'{key}: invalid story text parts')

    story.exact_keys(ui_doc, ('format', 'elf_sha256', 'targets'), 'UI targets')
    if ui_doc['format'] != UI_FORMAT or ui_doc['elf_sha256'] != story.BINDING['elf_sha256']:
        raise ValueError('UI target format or retail ELF binding drift')
    if not isinstance(ui_doc['targets'], dict) or not 0 < len(ui_doc['targets']) <= ui.MAX_STATIC_ROWS:
        raise ValueError('UI target map/count bound')
    for key, row in ui_doc['targets'].items():
        parts = _target_row(key, row)
        if (not UI_ID.fullmatch(key) or not isinstance(parts, list) or not parts or
                any(not _text(value) or ui.tokens(value) for value in parts)):
            raise ValueError(f'{key}: invalid authored UI parts or duplicate source controls')


def story_overlay(catalog, authored):
    story.exact_keys(authored, ('format', 'binding', 'targets'), 'story targets')
    if authored['format'] != STORY_FORMAT or authored['binding'] != catalog['binding']:
        raise ValueError('story target format or retail binding drift')
    retail = {row['id']: row for row in catalog['records']}
    result = {}
    for key, row in authored['targets'].items():
        source = retail.get(key)
        if source is None or row['source_sha256'] != source['source_sha256']:
            raise ValueError(f'{key}: story source identity drift')
        segments = list(source['segments'])
        for index, value in row['parts'].items():
            index = int(index)
            if index >= len(segments) or segments[index]['kind'] != 'text':
                raise ValueError(f'{key}: story part is not editable text')
            if value == segments[index]['text']:
                raise ValueError(f'{key}: unchanged original text does not belong in targets')
            segments[index] = {'kind': 'text', 'text': value}
        result[key] = {'source_sha256': row['source_sha256'], 'segments': segments}
    return {'format': resources.OVERLAY_FORMAT, 'binding': authored['binding'], 'targets': result}


def ui_catalog(elf, authored):
    story.exact_keys(authored, ('format', 'elf_sha256', 'targets'), 'UI targets')
    elf_hash = sha(elf)
    if authored['format'] != UI_FORMAT or authored['elf_sha256'] != elf_hash or elf_hash != story.BINDING['elf_sha256']:
        raise ValueError('UI target format or retail ELF binding drift')
    records = []
    for key, row in authored['targets'].items():
        match = UI_ID.fullmatch(key)
        if not match:
            raise ValueError(f'{key}: invalid UI source ID')
        offset = int(match[1], 16)
        end = elf.find(b'\0', offset, offset + 4096)
        if end < offset:
            raise ValueError(f'{key}: missing original NUL-inclusive C-string')
        origin = elf[offset:end + 1]
        if sha(origin) != row['source_sha256']:
            raise ValueError(f'{key}: UI source identity drift')
        ja = origin[:-1].decode('cp932')
        controls = ui.tokens(ja)
        parts = row['parts']
        if len(parts) != len(controls) + 1:
            raise ValueError(f'{key}: UI protected-control part count drift')
        ru = ''.join(p + token for p, token in zip(parts, [*controls, ''], strict=True))
        records.append({'id': key, 'offset_hex': f'0x{offset:08x}',
                        'source_hex': origin.hex(), 'ja': ja, 'ru': ru})
    return {'format': 'artonelico-retail-elf-ui-candidate-v1', 'source': {'sha256': elf_hash},
            'records': records}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sources = p.add_mutually_exclusive_group(required=True)
    sources.add_argument('--source', type=Path, help='Read-only extracted Japanese retail root (ELF and RPK.BIN)')
    sources.add_argument('--installed-game-data', type=Path, help='Compatible installed layout with assets/rpk')
    p.add_argument('--targets', type=Path, required=True, help='Directory with story.targets.json and ui.targets.json')
    p.add_argument('--out', type=Path, required=True, help='Existing scratch directory; refuses existing packages')
    a = p.parse_args()
    story_path, ui_path = (a.out / name for name in ('story.at1ru', 'ui.at1ui'))
    if not a.out.is_dir() or any(path.exists() or path.is_symlink() for path in (story_path, ui_path)):
        p.error('output directory must exist and contain neither output package')
    try:
        story_doc = story.load_json(a.targets / 'story.targets.json')
        ui_doc = story.load_json(a.targets / 'ui.targets.json')
        validate_authored_targets(story_doc, ui_doc)
        source = (resources.Source(a.source) if a.source else
                  resources.InstalledSource(a.installed_game_data.absolute()))
        catalog = source.catalog()
        overlay = story_overlay(catalog, story_doc)
        elf = source.executable.read_bytes()
        ui_input = ui_catalog(elf, ui_doc)
        story_payload = story.compile_package(source, catalog, overlay, 4)
        ui_payload, report = ui.compile_package(elf, ui_input)
        for path, payload in ((story_path, story_payload), (ui_path, ui_payload)):
            with path.open('xb') as stream:
                stream.write(payload)
    except (OSError, ValueError, UnicodeError, KeyError) as exc:
        p.error(str(exc))
    print(json.dumps({'story_records': len(overlay['targets']), 'story_sha256': sha(story_payload),
                      'ui_rows': report['count'], 'ui_sha256': sha(ui_payload)}, sort_keys=True))


if __name__ == '__main__':
    main()
