#!/usr/bin/env python3
"""Build AT1RU04/AT1UI01 from authored targets and the user's exact Japanese retail."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

import artonelico_resources as resources
import compile_native_text_overlay as story
import compile_native_ui_text as ui

STORY_FORMAT = 'at1-campaign-story-targets-v1'
UI_FORMAT = 'at1-campaign-ui-targets-v1'
HEX64 = re.compile(r'[0-9a-f]{64}')
STORY_ID = re.compile(r'Event/(?:0|[1-9][0-9]*)\.evd:(?:dialogue/(?:0|[1-9][0-9]*)|choice/(?:0|[1-9][0-9]*)/(?:0|[1-9][0-9]*))')
UI_ID = re.compile(r'SLPS_256\.04:ui/cstr/([0-9a-f]{8})')
PART = re.compile(r'0|[1-9][0-9]{0,3}')
LITERAL_ID = re.compile(r'[a-z][a-z0-9_.-]{0,63}')
MAX_OBSERVED_LITERALS = 32
MAX_LITERAL_CANDIDATES = 64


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
    if not isinstance(story_doc['targets'], dict) or not 0 < len(story_doc['targets']) <= story.MAX_TARGETS:
        raise ValueError('story target map/count bound')
    for key, row in story_doc['targets'].items():
        parts = _target_row(key, row)
        if (not STORY_ID.fullmatch(key) or not isinstance(parts, dict) or
                any(not PART.fullmatch(index) or not _text(value) for index, value in parts.items())):
            raise ValueError(f'{key}: invalid story text parts')

    check_ui_keys(ui_doc)
    if ui_doc['format'] != UI_FORMAT or ui_doc['elf_sha256'] != story.BINDING['elf_sha256']:
        raise ValueError('UI target format or retail ELF binding drift')
    if not isinstance(ui_doc['targets'], dict) or not 0 < len(ui_doc['targets']) <= ui.MAX_STATIC_ROWS:
        raise ValueError('UI target map/count bound')
    for key, row in ui_doc['targets'].items():
        parts = _target_row(key, row)
        if (not UI_ID.fullmatch(key) or not isinstance(parts, list) or not parts or
                any(not _text(value) or ui.tokens(value) for value in parts)):
            raise ValueError(f'{key}: invalid authored UI parts or duplicate source controls')
    validate_observed_literals(ui_doc.get('observed_literals', {}))


def check_ui_keys(authored):
    keys = ('format', 'elf_sha256', 'targets')
    if 'observed_literals' in authored:
        keys += ('observed_literals',)
    story.exact_keys(authored, keys, 'UI targets')


def validate_observed_literals(labels):
    """Bounded, source-only observations of complete visible UI literals.

    These are not replacement rules at runtime: only uniquely identified
    C-string offsets in the pinned retail data may become ordinary target rows.
    No original Japanese text or guessed offsets belong in the authored file.
    """
    if not isinstance(labels, dict) or len(labels) > MAX_OBSERVED_LITERALS:
        raise ValueError('invalid observed UI literal map')
    seen = set()
    for key, row in labels.items():
        story.exact_keys(row, ('candidates', 'parts'), key)
        if (not LITERAL_ID.fullmatch(key) or not isinstance(row['parts'], list)
                or not 0 < len(row['parts']) <= 8
                or any(not _text(value) or ui.tokens(value) for value in row['parts'])
                or not any(row['parts']) or not isinstance(row['candidates'], list)
                or not 0 < len(row['candidates']) <= MAX_LITERAL_CANDIDATES):
            raise ValueError(f'{key}: invalid observed literal or target parts')
        for candidate in row['candidates']:
            story.exact_keys(candidate, ('source_sha256', 'source_size'), key)
            digest, size = candidate['source_sha256'], candidate['source_size']
            if (not isinstance(digest, str) or not HEX64.fullmatch(digest)
                    or type(size) is not int or not 3 <= size <= 512 or digest in seen):
                raise ValueError(f'{key}: invalid/duplicate observed literal identity')
            seen.add(digest)


def static_string_sections(elf):
    """Mapped, allocated non-executable PROGBITS only; never search MIPS code.

    Source discovery is optional: a stripped or otherwise unmapped section
    cannot justify a new row but does not invalidate the explicit catalogue.
    """
    segments = ui.load_segments(elf)
    if len(elf) < 52:
        return
    shoff, = struct.unpack_from('<I', elf, 32)
    entsize, count = struct.unpack_from('<HH', elf, 46)
    if not shoff or entsize != 40 or not count or shoff + entsize * count > len(elf):
        return
    for i in range(count):
        _, kind, flags, va, off, size, _, _, _, _ = struct.unpack_from('<10I', elf, shoff + entsize * i)
        if kind == 1 and flags & 2 and not flags & 4 and size:
            if off + size > len(elf):
                continue
            try:
                if ui.guest_address(segments, off, size) != va:
                    continue
            except ValueError:
                continue
            yield off, off + size


def discover_observed_literals(data, sections, labels, existing):
    """Discover whole, aligned NUL-terminated standalone literal candidates.

    Refuse missing, interior/suffix, ambiguous or control-incompatible
    observations. Existing independently authored offsets are authoritative;
    they are never overwritten by discovery. A unique extra copy is eligible.
    """
    validate_observed_literals(labels)
    by_size = {}
    found = {name: set() for name in labels}
    for name, row in labels.items():
        for candidate in row['candidates']:
            by_size.setdefault(candidate['source_size'], {})[candidate['source_sha256']] = name
    whole_string = re.compile(rb'[^\x00]+\x00')
    for begin, end in sections:
        if not 0 <= begin <= end <= len(data):
            raise ValueError('observed UI literal section bounds')
        for match in whole_string.finditer(data, begin, end):
            offset, size = match.start(), match.end() - match.start()
            if offset & 3 or size not in by_size:
                continue
            name = by_size[size].get(sha(match[0]))
            if name is not None:
                found[name].add(offset)
    additions, report = {}, []
    for name, offsets in found.items():
        bound = sorted(off for off in offsets if f'SLPS_256.04:ui/cstr/{off:08x}' in existing)
        unknown = sorted(offsets.difference(bound))
        evidence = {'id': name, 'found': [f'{off:08x}' for off in sorted(offsets)]}
        if not unknown:
            evidence['status'] = 'already_bound' if bound else 'missing'
        elif len(unknown) != 1:
            evidence['status'] = 'ambiguous'
        else:
            offset = unknown[0]
            source = data[offset:data.index(b'\0', offset) + 1]
            parts = labels[name]['parts']
            try:
                controls = ui.tokens(source[:-1].decode('cp932'))
            except UnicodeError:
                controls = None
            if controls is None or len(parts) != len(controls) + 1 or any(not t.startswith('IM') for t in controls):
                evidence['status'] = 'control_mismatch'
            else:
                key = f'SLPS_256.04:ui/cstr/{offset:08x}'
                additions[key] = {'source_sha256': sha(source), 'parts': list(parts)}
                evidence.update(status='bound', offset=f'{offset:08x}')
        report.append(evidence)
    return additions, report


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


def ui_catalog(elf, authored, *, observed_report=None):
    check_ui_keys(authored)
    elf_hash = sha(elf)
    if authored['format'] != UI_FORMAT or authored['elf_sha256'] != elf_hash or elf_hash != story.BINDING['elf_sha256']:
        raise ValueError('UI target format or retail ELF binding drift')
    targets = authored['targets']
    # Optional diagnostics must not affect which authored rows compile.
    if labels := authored.get('observed_literals', {}):
        sections = list(static_string_sections(elf))
        if sections:
            additions, resolved = discover_observed_literals(elf, sections, labels, targets)
        else:
            validate_observed_literals(labels)
            additions = {}
            resolved = [{'id': name, 'found': [], 'status': 'unavailable'} for name in labels]
        targets = {**targets, **additions}
        if observed_report is not None:
            observed_report.extend(resolved)
        if len(targets) > ui.MAX_STATIC_ROWS:
            raise ValueError('observed literal/UI target map count bound')
    records = []
    for key, row in targets.items():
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


def verify_package(path, payload):
    if not path.is_file():
        raise ValueError(f'campaign package missing: {path}')
    expected = sha(payload)
    installed = resources.file_digest(path)
    if installed != expected:
        raise ValueError(f'stale campaign package: {path} (installed {installed}, expected {expected})')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sources = p.add_mutually_exclusive_group(required=True)
    sources.add_argument('--source', type=Path, help='Read-only extracted Japanese retail root (ELF and RPK.BIN)')
    sources.add_argument('--installed-game-data', type=Path, help='Compatible installed layout with assets/rpk')
    p.add_argument('--targets', type=Path, required=True, help='Directory with story.targets.json and ui.targets.json')
    destination = p.add_mutually_exclusive_group(required=True)
    destination.add_argument('--out', type=Path, help='Existing scratch directory; refuses existing packages')
    destination.add_argument('--check', type=Path, metavar='DIR',
                             help='Verify existing story.at1ru and ui.at1ui against authored targets without writing')
    p.add_argument('--preserve-nested-quotes', action='store_true',
                   help='Experimental typed Russian nested quotes; requires supported proportional PLAYER')
    a = p.parse_args()
    directory = a.check or a.out
    story_path, ui_path = (directory / name for name in ('story.at1ru', 'ui.at1ui'))
    if a.check and not directory.is_dir():
        p.error('campaign package directory must exist')
    if a.out and (not directory.is_dir() or any(
            path.exists() or path.is_symlink() for path in (story_path, ui_path))):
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
        observed_report = []
        ui_input = ui_catalog(elf, ui_doc, observed_report=observed_report)
        story_payload = story.compile_package(source, catalog, overlay, preserve_nested_quotes=a.preserve_nested_quotes)
        ui_payload, report = ui.compile_package(elf, ui_input)
        for path, payload in ((story_path, story_payload), (ui_path, ui_payload)):
            if a.check:
                verify_package(path, payload)
            else:
                with path.open('xb') as stream:
                    stream.write(payload)
    except (OSError, ValueError, UnicodeError, KeyError) as exc:
        p.error(str(exc))
    print(json.dumps({'story_records': len(overlay['targets']), 'story_sha256': sha(story_payload),
                      'ui_rows': report['count'], 'ui_sha256': sha(ui_payload),
                      'observed_ui_literals': observed_report}, sort_keys=True))


if __name__ == '__main__':
    main()
