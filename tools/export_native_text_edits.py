#!/usr/bin/env python3
"""Export the editable UTF-8 text runs from an existing AT1RU02/03 story package."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct

from compile_native_text_overlay import (
    BINDING, MAGIC, RUSSIAN, V3_MAGIC, VIRTUAL_ASCII, VIRTUAL_PUNCTUATION,
    layout, story_control,
)

PACKAGE_HEADER = struct.Struct('<8s32s32s32sI')
ROW_HEADER = struct.Struct('<6I32s32s')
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


def export_edits(package: bytes) -> str:
    if not PACKAGE_HEADER.size + 32 <= len(package) <= 64 << 20:
        raise ValueError('story package size bound')
    payload = memoryview(package)[:-32]
    if hashlib.sha256(payload).digest() != package[-32:]:
        raise ValueError('story package checksum drift')
    magic, elf, rpk, index, count = PACKAGE_HEADER.unpack_from(payload)
    if magic not in (MAGIC, V3_MAGIC) or count > 4096:
        raise ValueError('story package format/count bound')
    actual_binding = (elf.hex(), rpk.hex(), index.hex())
    expected_binding = tuple(BINDING[key] for key in ('elf_sha256', 'rpk_sha256', 'index_sha256'))
    if actual_binding != expected_binding:
        raise ValueError('story package retail binding drift')
    version = 2 if magic == MAGIC else 3
    lines = [f'AT1TEXT1\t{hashlib.sha256(package).hexdigest()}', *COMMENTS]
    at = PACKAGE_HEADER.size
    seen = set()
    for _ in range(count):
        if at + ROW_HEADER.size > len(payload):
            raise ValueError('truncated story package row')
        event, ordinal, offset, source_len, text_len, evd_len, evd_hash, source_hash = ROW_HEADER.unpack_from(payload, at)
        at += ROW_HEADER.size
        end = at + evd_len + text_len
        if (event > 0x7fffffff or not 0 < text_len <= 4096 or not 0 < evd_len <= 1 << 20
                or end > len(payload) or not 0 < source_len <= evd_len - offset):
            raise ValueError('story package row bound')
        if ordinal & 0x80000000:
            group, option = (ordinal >> 16) & 0x7fff, ordinal & 0xffff
            if version != 3 or group >= 20 or option >= 9:
                raise ValueError('story package choice identity')
            key = f'Event/{event}.evd:choice/{group}/{option}'
        else:
            key = f'Event/{event}.evd:dialogue/{ordinal}'
        if key in seen:
            raise ValueError('duplicate story package identity: ' + key)
        seen.add(key)
        if (hashlib.sha256(payload[at:at + evd_len]).digest() != evd_hash
                or hashlib.sha256(payload[at + offset:at + offset + source_len]).digest() != source_hash):
            raise ValueError('story package source identity drift: ' + key)
        text = bytes(payload[at + evd_len:end])
        at = end
        layout(text, 13, version)
        cursor, part = 0, 0
        while cursor + 1 < len(text):
            if text[cursor] < 0x80:
                cursor += story_control(text, cursor, version)[1]
                continue
            run = []
            while (character := EDITABLE.get(text[cursor:cursor + 2])) is not None:
                run.append(character)
                cursor += 2
            if run:
                escaped = ''.join(run).replace('\\', '\\\\')
                lines.append(f'{key}\t{part}\t{escaped}')
                part += 1
            else:
                cursor += 2
    if at != len(payload):
        raise ValueError('story package EOF/trailing bytes')
    return '\n'.join(lines) + '\n'


def main() -> None:
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('package', type=Path)
    cli.add_argument('output', type=Path)
    args = cli.parse_args()
    try:
        with args.package.open('rb') as source:
            exported = export_edits(source.read((64 << 20) + 1))
        with args.output.open('x', encoding='utf-8', newline='\n') as target:
            target.write(exported)
    except (OSError, ValueError) as exc:
        cli.error(str(exc))


if __name__ == '__main__':
    main()
