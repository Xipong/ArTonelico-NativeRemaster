#!/usr/bin/env python3
"""Compile the supplied ELF C-string translations, never patch an ELF.

AT1UI01: magic[8], ELF SHA256[32], row_count:u32, then rows
(file_offset,source_size,target_size,flags):u32[4], source incl NUL, target incl NUL.
Flag 1 denotes a printf template retained but NOT admitted to direct rendering.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
from compile_native_text_overlay import (BINDING, ASCII_SPECIAL, VIRTUAL_ASCII, VIRTUAL_PUNCTUATION,
                                         RUSSIAN, font_pairs, load_json)

MAGIC = b'AT1UI01\0'
PROTECTED = re.compile(r'CR|IM[0-9A-Fa-f]{2}|SP[0-9A-Fa-f]{2}|%s')


def load_segments(elf: bytes):
    if elf[:7] != b'\x7fELF\x01\x01\x01':
        raise ValueError('requires ELF32 little endian')
    phoff, = struct.unpack_from('<I', elf, 28)
    entsize, count = struct.unpack_from('<HH', elf, 42)
    if entsize != 32 or not 0 < count <= 64:
        raise ValueError('program headers')
    result = []
    for i in range(count):
        typ, off, va, _, size, memsize, flags, align = struct.unpack_from('<8I', elf, phoff+i*entsize)
        if typ == 1:
            if off+size > len(elf) or memsize < size or va+memsize > 0x2000000:
                raise ValueError('PT_LOAD bounds')
            result.append((off, va, size, memsize))
    return result


def guest_address(segments, offset, size):
    hits = [va+offset-off for off, va, n, _ in segments if off <= offset and offset+size <= off+n]
    if len(hits) != 1:
        raise ValueError('source is not in exactly one file-backed PT_LOAD')
    return hits[0]


def tokens(text):
    return PROTECTED.findall(text)


def lower(text, pairs):
    out = bytearray()
    at = 0
    for match in list(PROTECTED.finditer(text)) + [None]:
        end = match.start() if match else len(text)
        for ch in text[at:end]:
            if ch in VIRTUAL_ASCII:
                out += VIRTUAL_ASCII[ch]
            elif ch in VIRTUAL_PUNCTUATION:
                out += VIRTUAL_PUNCTUATION[ch]
            else:
                ch = ASCII_SPECIAL.get(ch, ch)
                if ord(ch) < 32 or 0xe000 <= ord(ch) <= 0xf8ff:
                    raise ValueError(f'unsupported authored scalar U+{ord(ch):04X}')
                raw = ch.encode('cp932', errors='strict')
                if len(raw) != 2 or raw.decode('cp932') != ch or (ch not in RUSSIAN and raw not in pairs):
                    raise ValueError(f'unsupported bound glyph U+{ord(ch):04X}')
                out += raw
        if match:
            out += match[0].encode('ascii')
            at = match.end()
    if len(out) > 4095:
        raise ValueError('target exceeds 4096 NUL-inclusive bytes')
    return bytes(out) + b'\0'


def compile_package(elf: bytes, catalog):
    elf_hash = hashlib.sha256(elf).hexdigest()
    if elf_hash != BINDING['elf_sha256'] or catalog['source']['sha256'] != elf_hash:
        raise ValueError('actual ELF/catalog binding drift')
    if catalog['format'] != 'artonelico-retail-elf-ui-candidate-v1':
        raise ValueError('UI source format')
    segments, pairs = load_segments(elf), font_pairs(elf)
    records = catalog['records']
    if not 0 < len(records) <= 4096:
        raise ValueError('UI record count')
    out = bytearray(MAGIC + bytes.fromhex(elf_hash) + struct.pack('<I', len(records)))
    seen = set()
    report = {'format': 'at1-native-ui-compile-v1', 'elf_sha256': elf_hash,
              'records': [], 'coverage': 'prepared targets, NOT runtime reachability or visual acceptance'}
    for r in records:
        try:
            if not re.fullmatch(r'0x[0-9a-fA-F]{8}', r['offset_hex']):
                raise ValueError('file offset format')
            off = int(r['offset_hex'], 16)
            if r['id'] != f'SLPS_256.04:ui/cstr/{off:08x}' or off in seen:
                raise ValueError('record ID/duplicate offset')
            seen.add(off)
            source = bytes.fromhex(r['source_hex'])
            if not 0 < len(source) <= 4096 or source[-1] != 0 or 0 in source[:-1]:
                raise ValueError('source C-string bounds/NUL')
            va = guest_address(segments, off, len(source))
            if elf[off:off+len(source)] != source or source[:-1].decode('cp932') != r['ja']:
                raise ValueError('actual source bytes/ja drift')
            ru = r['ru']
            if not isinstance(ru, str) or not ru:
                raise ValueError('missing Russian translation')
            if tokens(r['ja']) != tokens(ru):
                raise ValueError('protected native controls/format tokens changed')
            target = lower(ru, pairs)
            flags = int('%s' in r['ja'])
            out += struct.pack('<4I', off, len(source), len(target), flags) + source + target
            report['records'].append({'id': r['id'], 'source_va': f'0x{va:08x}',
                                      'source_bytes': len(source), 'target_bytes': len(target),
                                      'status': 'deferred_printf_template' if flags else 'direct_consumer_candidate'})
        except (ValueError, UnicodeError, KeyError, TypeError) as exc:
            raise ValueError(f"{r.get('id', '?')}: {exc}") from exc
    report['count'] = len(records)
    report['direct_candidates'] = sum(r['status'] == 'direct_consumer_candidate' for r in report['records'])
    report['deferred_templates'] = report['count'] - report['direct_candidates']
    report['package_sha256'] = hashlib.sha256(out).hexdigest()
    return bytes(out), report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--catalog', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if args.output.exists() or (args.report and args.report.exists()):
        parser.error('refusing existing output/report')
    payload, report = compile_package(args.elf.read_bytes(), load_json(args.catalog))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open('xb') as f:
        f.write(payload)
    if args.report:
        with args.report.open('x', encoding='utf-8') as f:
            json.dump(report, f, ensure_ascii=False, indent=2)
    print(json.dumps({k: v for k, v in report.items() if k != 'records'}))


if __name__ == '__main__':
    main()
