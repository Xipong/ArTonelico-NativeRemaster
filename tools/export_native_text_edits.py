#!/usr/bin/env python3
"""Export the editable UTF-8 text runs from an existing AT1RU02/03/04 story package."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct

from artonelico_resources import parse_evd
from compile_native_text_overlay import (
    BINDING, MAGIC, MAX_EVENTS, MAX_EVD, MAX_PACKAGE, MAX_V4_TARGETS,
    RUSSIAN, V3_MAGIC, V4_MAGIC, VIRTUAL_ASCII, VIRTUAL_PUNCTUATION,
    choice_edit_bounds, choice_literal, layout, story_control,
)

PACKAGE_HEADER = struct.Struct('<8s32s32s32sI')
ROW_HEADER = struct.Struct('<6I32s32s')
V4_EVENT_HEADER = struct.Struct('<2I32s')
V4_ROW_HEADER = struct.Struct('<5I32s')
MAX_EDITS = 4 << 20  # Native read_edits file bound.
# Mirrors the portable native edit alphabet. All other guest glyphs are
# read-only anchors, just like controls. Decode aliases to their canonical form.
EDITABLE = {wire: scalar for scalar, wire in (VIRTUAL_ASCII | VIRTUAL_PUNCTUATION).items()}
EDITABLE.update({scalar.encode('cp932'): scalar for scalar in RUSSIAN + '　‘’“”―×○'})
COMMENTS = (
    '# Русский пролог. Изменяйте текст после второго знака табуляции.',
    '# Слева указаны ID реплики или варианта выбора и номер части (с 0).',
    '# Для дополнительного переноса в реплике введите \\n, для обратной косой черты — \\\\.',
    '# Управляющие команды и имеющиеся переносы сохраняются из opening.at1ru.',
    '# Удаление строки возвращает исходный перевод этой части. Изменения видны после перезапуска.',
)
V4_COMMENTS = (
    '# Русский сюжет. Изменяйте текст после второго знака табуляции.',
    *COMMENTS[1:3],
    '# Команды, имеющиеся переносы и исходные литералы вариантов сохраняются из базового .at1ru.',
    COMMENTS[4],
)


def _v4_events(payload, at, target_count):
    if at + 4 > len(payload):
        raise ValueError('truncated V4 event table count')
    count, = struct.unpack_from('<I', payload, at)
    at += 4
    if count > min(MAX_EVENTS, target_count):
        raise ValueError('V4 event table count bound')
    events = {}
    for _ in range(count):
        if at + V4_EVENT_HEADER.size > len(payload):
            raise ValueError('truncated V4 event header')
        event, size, digest = V4_EVENT_HEADER.unpack_from(payload, at)
        at += V4_EVENT_HEADER.size
        if event > 0x7fffffff or not 16 <= size <= MAX_EVD or size > len(payload) - at:
            raise ValueError('V4 event table field bound')
        if event in events:
            raise ValueError('duplicate V4 event table identity')
        evd = payload[at:at + size]
        if hashlib.sha256(evd).digest() != digest:
            raise ValueError('V4 event table source hash drift')
        # Hashes establish package-internal identity, not retail provenance.
        # Bind each ID to its exact record span; the native reader checks the RPK.
        records = {r.key: (r.text_offset, len(r.raw)) for r in parse_evd(bytes(evd)).records}
        events[event] = (evd, records)
        at += size
    return events, at


def _controls(raw, version):
    at = 0
    while at + 1 < len(raw):
        if raw[at] >= 0x80:
            if at + 2 >= len(raw):
                raise ValueError('source pair bound')
            at += 2
        else:
            end = at + story_control(raw, at, version)[1]
            yield raw[at:end]
            at = end


def _validate_controls(source, target, version, key):
    # Match the native reader: controls are immutable, with added CR allowed.
    source_controls = _controls(source, version)
    expected = next(source_controls, None)
    for token in _controls(target, version):
        if token == expected:
            expected = next(source_controls, None)
        elif token != b'CR':
            raise ValueError('protected source controls changed: ' + key)
    if expected is not None:
        raise ValueError('protected source controls missing: ' + key)


def export_edits(package: bytes) -> str:
    if not PACKAGE_HEADER.size + 32 <= len(package) <= MAX_PACKAGE:
        raise ValueError('story package size bound')
    payload = memoryview(package)[:-32]
    if hashlib.sha256(payload).digest() != package[-32:]:
        raise ValueError('story package checksum drift')
    magic, elf, rpk, index, count = PACKAGE_HEADER.unpack_from(payload)
    compact = magic == V4_MAGIC
    if magic not in (MAGIC, V3_MAGIC, V4_MAGIC) or count > (MAX_V4_TARGETS if compact else 4096):
        raise ValueError('story package format/count bound')
    actual_binding = (elf.hex(), rpk.hex(), index.hex())
    expected_binding = tuple(BINDING[key] for key in ('elf_sha256', 'rpk_sha256', 'index_sha256'))
    if actual_binding != expected_binding:
        raise ValueError('story package retail binding drift')
    # V4 changes the storage, not the V3 text/control grammar.
    version = 2 if magic == MAGIC else 3
    lines = [f'AT1TEXT1\t{hashlib.sha256(package).hexdigest()}', *(V4_COMMENTS if compact else COMMENTS)]
    edits_size = sum(len(line.encode('utf-8')) + 1 for line in lines)
    events, at = _v4_events(payload, PACKAGE_HEADER.size, count) if compact else ({}, PACKAGE_HEADER.size)
    unused_events = set(events)
    header = V4_ROW_HEADER if compact else ROW_HEADER
    seen = set()
    for _ in range(count):
        if at + header.size > len(payload):
            raise ValueError('truncated story package row')
        if compact:
            event, ordinal, offset, source_len, text_len, source_hash = header.unpack_from(payload, at)
            at += header.size
            if event not in events:
                raise ValueError('V4 target event absent from table')
            evd, records = events[event]
            evd_hash = None
            unused_events.discard(event)
        else:
            event, ordinal, offset, source_len, text_len, evd_len, evd_hash, source_hash = header.unpack_from(payload, at)
            at += header.size
            if not 0 < evd_len <= MAX_EVD or evd_len > len(payload) - at:
                raise ValueError('story package row bound')
            evd = payload[at:at + evd_len]
            at += evd_len
            records = None
        end = at + text_len
        if (event > 0x7fffffff or not 0 < text_len <= 4096 or end > len(payload)
                or not 0 < source_len <= len(evd) - offset):
            raise ValueError('story package row bound')
        is_choice = bool(ordinal & 0x80000000)
        if is_choice:
            group, option = (ordinal >> 16) & 0x7fff, ordinal & 0xffff
            if version != 3 or group >= 20 or option >= 9:
                raise ValueError('story package choice identity')
            record = f'choice/{group}/{option}'
        else:
            record = f'dialogue/{ordinal}'
        key = f'Event/{event}.evd:{record}'
        if key in seen:
            raise ValueError('duplicate story package identity: ' + key)
        seen.add(key)
        if records is not None and records.get(record) != (offset, source_len):
            raise ValueError('V4 source span identity drift: ' + key)
        source = evd[offset:offset + source_len]
        if ((evd_hash is not None and hashlib.sha256(evd).digest() != evd_hash)
                or hashlib.sha256(source).digest() != source_hash):
            raise ValueError('story package source identity drift: ' + key)
        if is_choice and not compact:
            # Legacy V3 repeats the EVD. Do not authenticate a literal at an
            # arbitrary offset just because the embedded source hash matches.
            if not any(r.key == record and (r.text_offset, len(r.raw)) == (offset, source_len)
                       for r in parse_evd(bytes(evd)).records):
                raise ValueError('V3 choice source span identity drift: ' + key)
        text = bytes(payload[at:end])
        at = end
        layout(text, 13, version)
        literal = choice_literal(source) if is_choice else b''
        try:
            cursor, edit_end = choice_edit_bounds(text, literal)
        except ValueError as exc:
            raise ValueError(f'{key}: {exc}') from exc
        if not literal and (compact or is_choice):
            _validate_controls(bytes(source), text, version, key)
        part = 0
        while cursor < edit_end:
            if text[cursor] < 0x80:
                cursor += story_control(text, cursor, version)[1]
                continue
            run = []
            while cursor < edit_end and (character := EDITABLE.get(text[cursor:cursor + 2])) is not None:
                run.append(character)
                cursor += 2
            if run:
                escaped = ''.join(run).replace('\\', '\\\\')
                line = f'{key}\t{part}\t{escaped}'
                if compact:
                    edits_size += len(line.encode('utf-8')) + 1
                    if edits_size > MAX_EDITS:
                        raise ValueError('editable story text exceeds native 4 MiB bound')
                lines.append(line)
                part += 1
            else:
                # The bound retail FontList has no CP932 user-defined pairs.
                # A private wire code must resolve to an owned editable glyph,
                # not be silently exported as an unidentified anchor.
                if 0xf0 <= text[cursor] <= 0xf9:
                    raise ValueError('unsupported private story glyph: ' + key)
                cursor += 2

    if at != len(payload):
        raise ValueError('story package EOF/trailing bytes')
    if unused_events:
        raise ValueError('unreferenced V4 event table entry')
    return '\n'.join(lines) + '\n'


def main() -> None:
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('package', type=Path)
    cli.add_argument('output', type=Path)
    args = cli.parse_args()
    try:
        with args.package.open('rb') as source:
            exported = export_edits(source.read(MAX_PACKAGE + 1))
        with args.output.open('x', encoding='utf-8', newline='\n') as target:
            target.write(exported)
    except (OSError, ValueError) as exc:
        cli.error(str(exc))


if __name__ == '__main__':
    main()
