#!/usr/bin/env python3
"""Compile the supplied ELF C-string translations, never patch an ELF.

AT1UI01: magic[8], ELF SHA256[32], row_count:u32, then rows
(file_offset,source_size,target_size,flags):u32[4], source incl NUL, target incl NUL.
Nonzero flags denote the number of protected format slots, never a direct-render row.
Multi-slot flags require a source-bound template with a matching slot count.
"""
from __future__ import annotations
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct
from game_source_bindings import ElfImage
from compile_native_text_overlay import (BINDING, ASCII_SPECIAL, VIRTUAL_ASCII, VIRTUAL_PUNCTUATION,
                                         VIRTUAL_PAIRS, RUSSIAN, exact_keys, font_pairs, load_json)

MAGIC = b'AT1UI01\0'
ROW = struct.Struct('<4I')
MAX_PACKAGE = 32 << 20
# Match the native Target and two index reservations, independent of guest bytes.
STATIC_INDEX_BUDGET = 8 << 20
STATIC_ROW_CHARGE = 256
MAX_STATIC_ROWS = STATIC_INDEX_BUDGET // STATIC_ROW_CHARGE
# UI-only authoring hint; normalize to the owned ASCII blank on package load.
# This is not a new font glyph or a guest/story control.
JOIN_SPACE_PAIR = b'\xf0\xa2'
AUTHORED_GLYPHS = VIRTUAL_ASCII | VIRTUAL_PUNCTUATION
WIRE_GLYPHS = {pair.decode('cp932'): pair for pair in VIRTUAL_PAIRS}
WIRE_JOIN = JOIN_SPACE_PAIR.decode('cp932')
WIRE_SPACE = VIRTUAL_ASCII[' '].decode('cp932')
# A legacy inline font command owns its complete ASCII payload, even if the
# payload looks like a CR/IM tag. The next alternate-font prefix or non-ASCII
# glyph ends the run; ## is the original zero-width explicit terminator.
PROTECTED = re.compile(r'#[01][\x20-\x22\x24-\x7e]*|##|CR|IM[0-9A-Fa-f]{2}|SP[0-9A-Fa-f]{2}|%[sd]')
VIOLA_WORKBOOK_BASE_SHA256 = 'ae26b10c8e7a14a1ed1d0455a112f19d50d963eb3a4efe80d5932febf6b9a43e'
RECIPE_TEMPLATES = {0x9604e0: 1, 0x9605e8: 1, 0x960700: 1, 0x960810: 1,
                    0x9605b0: 2, 0x9606c8: 2, 0x9607d0: 2, 0x960900: 2,
                    0x960a50: 1, 0x960a78: 1, 0x960af8: 3, 0x960b38: 4,
                    0x960b88: 4, 0x960bd8: 1, 0x960ee8: 1, 0x960ef8: 1, 0x960f18: 1}
PICKUP_TEMPLATES = {0x90c260: 1, 0x90c278: 1, 0x90c2b0: 2, 0x90c2d0: 1,
                     0x9115d8: 2, 0x93d700: 1}
RECEIPT_TEMPLATES = {0x92e0b0: 1}
ITEM_CATEGORY = 0x92e128
ITEM_USES = {0x92e158, 0x92e168, 0x92e178, 0x97a4c0, 0x97a4c8, 0x97a4d0}
SALON_TEMPLATES = {0x93ee00: 1, 0x93efd0: 1, 0x93f1c8: 1, 0x93f3d0: 1}
PROCUREMENT_TEMPLATES = {0x93d538: 1, 0x93d590: 1, 0x93d5e0: 1, 0x93d630: 1}
LEARNED_SKILL_TEMPLATES = {0x941860: 1, 0x941870: 2, 0x941880: 2}
TEMPLATE_GROUPS = {
    'recipe_consumer_template': RECIPE_TEMPLATES,
    'field_pickup_template': PICKUP_TEMPLATES,
    'inventory_receipt_template': RECEIPT_TEMPLATES,
    'salon_price_template': SALON_TEMPLATES,
    'item_category_template': {ITEM_CATEGORY: 1},
    'procurement_template': PROCUREMENT_TEMPLATES,
    'learned_skill_template': LEARNED_SKILL_TEMPLATES,
}
UI_TEMPLATES = {off: slots for group in TEMPLATE_GROUPS.values() for off, slots in group.items()}
TEMPLATE_STATUS = {off: status for status, group in TEMPLATE_GROUPS.items() for off in group}


def template_slots(offset, source_tokens):
    if '%d' in source_tokens or offset == 0x90c260:
        if offset != 0x90c260 or source_tokens != ['%d']:
            raise ValueError('unbound currency template')
        return 1
    slots = source_tokens.count('%s')
    expected = UI_TEMPLATES.get(offset)
    if (expected is not None and expected != slots) or (slots > 1 and expected is None):
        raise ValueError('unbound UI printf template slots')
    return slots


def tokens(text):
    return PROTECTED.findall(text)


def lower(text, pairs, *, source_tokens=None, inherited=False):
    if not isinstance(text, str) or not text:
        raise ValueError('missing Russian translation')
    # Keep private glyphs distinct from both retail glyphs and ASCII commands.
    # Only the join hint needs its text semantics before validating the row.
    glyphs = WIRE_GLYPHS if inherited else AUTHORED_GLYPHS
    if inherited:
        text = text.replace(WIRE_JOIN, '\u00a0')
    matches = list(PROTECTED.finditer(text))
    if source_tokens is not None and [m[0] for m in matches] != source_tokens:
        raise ValueError('protected native controls/format tokens changed')
    if '\u00a0' in text:
        if JOIN_SPACE_PAIR in pairs:
            raise ValueError('UI nonbreaking space collides with original FontList')
        if any(m[0] != 'CR' for m in matches):
            raise ValueError('UI nonbreaking space requires plain static text')
    if len(text) - sum(len(m[0]) for m in matches) > 255:
        raise ValueError('native glyph counter exceeds 255')
    out = bytearray()
    at = 0
    for match in [*matches, None]:
        end = match.start() if match else len(text)
        segment = text[at:end]
        for index, ch in enumerate(segment):
            if ch == '\u00a0':
                if (index == 0 or index+1 == len(segment)
                        or any(c.isspace() or (inherited and c == WIRE_SPACE)
                               for c in (segment[index-1], segment[index+1]))):
                    raise ValueError('UI nonbreaking space must join two plain text tokens')
                out += JOIN_SPACE_PAIR
            elif ch in glyphs:
                out += glyphs[ch]
            else:
                if not inherited:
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
    image, pairs = ElfImage(elf), font_pairs(elf)
    records = catalog['records']
    if not 0 < len(records) <= MAX_STATIC_ROWS:
        raise ValueError('UI record count')
    out = bytearray(MAGIC + bytes.fromhex(elf_hash) + struct.pack('<I', len(records)))
    seen = set()
    report = {'format': 'at1-native-ui-compile-v1', 'elf_sha256': elf_hash,
              'records': [], 'coverage': 'prepared targets, NOT runtime reachability or visual acceptance'}
    for r in records:
        if not isinstance(r, dict):
            raise ValueError('UI record must be an object')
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
            va = image.address(off, len(source))
            if elf[off:off+len(source)] != source or source[:-1].decode('cp932') != r['ja']:
                raise ValueError('actual source bytes/ja drift')
            source_tokens = tokens(r['ja'])
            target = lower(r['ru'], pairs, source_tokens=source_tokens)
            flags = template_slots(off, source_tokens)
            out += ROW.pack(off, len(source), len(target), flags) + source + target
            if len(out) > MAX_PACKAGE:
                raise ValueError('UI package exceeds 32 MiB')
            report['records'].append({'id': r['id'], 'source_va': f'0x{va:08x}',
                                      'source_bytes': len(source), 'target_bytes': len(target),
                                      'status': (TEMPLATE_STATUS.get(off, 'deferred_printf_template')
                                                 if flags else 'direct_consumer_candidate')})
        except (ValueError, UnicodeError, KeyError, TypeError) as exc:
            raise ValueError(f"{r.get('id', '?')}: {exc}") from exc
    # The opening workbook ships the format alone. It cannot supply the
    # six item-use operands found in the complete campaign catalog.
    if ITEM_CATEGORY in seen and not ITEM_USES <= seen:
        for row in report['records']:
            if row['status'] == 'item_category_template':
                row['status'] = 'deferred_printf_template'
    report['count'] = len(records)
    counts = Counter(row['status'] for row in report['records'])
    report['direct_candidates'] = counts['direct_consumer_candidate']
    report['deferred_templates'] = counts['deferred_printf_template']
    report['recipe_templates'] = counts['recipe_consumer_template']
    report['field_pickup_templates'] = counts['field_pickup_template']
    for status in ('inventory_receipt_template', 'procurement_template', 'learned_skill_template',
                   'salon_price_template', 'item_category_template'):
        if counts[status]:
            report[status + 's'] = counts[status]
    report['package_sha256'] = hashlib.sha256(out).hexdigest()
    return bytes(out), report


def add_viola_caption(elf: bytes, base: bytes):
    """Extend the exact accepted workbook payload without changing its rows."""
    base_hash = hashlib.sha256(base).hexdigest()
    if base_hash != VIOLA_WORKBOOK_BASE_SHA256:
        raise ValueError('Viola caption requires the exact approved 263-row workbook base')
    # Event/8.evd:dialogue/13 selects image 49 (AT_NAME05, UV 134,144).
    # The retail character-label table also points to this exact C-string;
    # the other same-spelling ELF occurrences are not caption source rows.
    offset, ja = 0x008b3230, 'レーヴァテイル'
    added, report = compile_package(elf, {
        'format': 'artonelico-retail-elf-ui-candidate-v1',
        'source': {'sha256': BINDING['elf_sha256']},
        'records': [{'id': f'SLPS_256.04:ui/cstr/{offset:08x}',
                     'offset_hex': f'0x{offset:08x}',
                     'source_hex': (ja.encode('cp932') + b'\0').hex(),
                     'ja': ja, 'ru': 'Рейватейль'}],
    })
    count, = struct.unpack_from('<I', base, 40)
    out = base[:40] + struct.pack('<I', count + 1) + base[44:] + added[44:]
    report['added_records'] = report.pop('records')
    report.update(format='at1-native-ui-viola-caption-v1', base_sha256=base_hash,
                  count=count + 1, direct_candidates=count,
                  deferred_templates=1, package_sha256=hashlib.sha256(out).hexdigest())
    return out, report


def edit_package(elf: bytes, base: bytes, edits):
    """Lower sparse Unicode targets against the packaged C-string identities."""
    exact_keys(edits, ('base_sha256', 'targets'), 'UI edits')
    base_hash = hashlib.sha256(base).hexdigest()
    if edits['base_sha256'] != base_hash:
        raise ValueError('base package SHA-256 mismatch')
    targets = edits['targets']
    if not isinstance(targets, dict) or len(targets) > MAX_STATIC_ROWS:
        raise ValueError(f'UI edits targets must be an object with at most {MAX_STATIC_ROWS} IDs')
    for key in targets:
        if not re.fullmatch(r'SLPS_256\.04:ui/cstr/[0-9a-f]{8}', key):
            raise ValueError(f'invalid UI label ID: {key!r}')
    elf_hash = hashlib.sha256(elf).hexdigest()
    if (elf_hash != BINDING['elf_sha256'] or not 44 <= len(base) <= MAX_PACKAGE
            or base[:40] != MAGIC + bytes.fromhex(elf_hash)):
        raise ValueError('UI base package format or exact ELF binding')
    count, = struct.unpack_from('<I', base, 40)
    if not 0 < count <= min(MAX_STATIC_ROWS, (len(base) - 44) // (ROW.size + 2)):
        raise ValueError('UI base record count')
    image, pairs = ElfImage(elf), font_pairs(elf)
    pos = 44
    out = bytearray(base[:pos])
    seen, changed = set(), []
    for _ in range(count):
        if pos + ROW.size > len(base):
            raise ValueError('truncated UI base row')
        offset, ns, nt, flags = ROW.unpack_from(base, pos)
        begin, end = pos + ROW.size, pos + ROW.size + ns + nt
        key = f'SLPS_256.04:ui/cstr/{offset:08x}'
        if key in seen or not (0 < ns <= 4096 and 0 < nt <= 4096) or end > len(base):
            raise ValueError(f'{key}: duplicate UI base ID or row bounds')
        seen.add(key)
        source, target = base[begin:begin+ns], base[begin+ns:end]
        image.address(offset, ns)
        if source != elf[offset:offset+ns] or any(s[-1] != 0 or 0 in s[:-1] for s in (source, target)):
            raise ValueError(f'{key}: UI base source bytes or C-string terminator drift')
        try:
            controls = tokens(source[:-1].decode('cp932'))
            if flags != template_slots(offset, controls):
                raise ValueError('UI base flags drift')
            # A matching file digest proves which input was edited, not
            # that an unchanged row can be consumed by the native parser.
            inherited = target[:-1].decode('cp932')
            if lower(inherited, pairs, source_tokens=controls, inherited=True) != target:
                raise ValueError('UI base target encoding drift')
            if key not in targets:
                out += base[pos:end]
                pos = end
                continue
            if flags:
                raise ValueError('deferred printf template is not a direct UI label')
            edited = lower(targets[key], pairs, source_tokens=controls)
        except ValueError as exc:
            raise ValueError(f'{key}: {exc}') from exc
        if edited != target:
            changed.append(key)
        out += ROW.pack(offset, ns, len(edited), flags) + source + edited
        pos = end
    if pos != len(base):
        raise ValueError('UI base package has trailing bytes')
    if unknown := targets.keys() - seen:
        raise ValueError(f'unknown UI label ID: {min(unknown)}')
    if len(out) > MAX_PACKAGE:
        raise ValueError('edited UI package exceeds 32 MiB')
    return bytes(out), {'format': 'at1-native-ui-edit-v1', 'base_sha256': base_hash,
                        'elf_sha256': elf_hash, 'count': count, 'changed_ids': changed,
                        'package_sha256': hashlib.sha256(out).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf', type=Path, required=True)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--catalog', type=Path, help='source-bound authoring catalog')
    source.add_argument('--base-package', type=Path, help='existing AT1UI01, with --edits or --add-viola-caption')
    change = parser.add_mutually_exclusive_group()
    change.add_argument('--edits', type=Path, help='UTF-8 JSON with base_sha256 and targets by UI label ID')
    change.add_argument('--add-viola-caption', action='store_true',
                        help='append the reviewed caption to the exact workbook baseline (catalog or compiled base)')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if args.base_package and not (args.edits or args.add_viola_caption):
        parser.error('--base-package requires --edits or --add-viola-caption')
    if args.edits and not args.base_package:
        parser.error('--edits requires --base-package')
    if args.output.exists() or (args.report and args.report.exists()):
        parser.error('refusing existing output/report')
    try:
        elf = args.elf.read_bytes()
        if args.catalog:
            payload, report = compile_package(elf, load_json(args.catalog))
            if args.add_viola_caption:
                payload, report = add_viola_caption(elf, payload)
        else:
            with args.base_package.open('rb') as f:
                base = f.read(MAX_PACKAGE + 1)
            if len(base) > MAX_PACKAGE:
                raise ValueError('UI base package exceeds 32 MiB')
            if args.add_viola_caption:
                payload, report = add_viola_caption(elf, base)
            else:
                payload, report = edit_package(elf, base, load_json(args.edits))
    except (OSError, ValueError, struct.error) as exc:
        parser.error(str(exc))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open('xb') as f:
        f.write(payload)
    if args.report:
        with args.report.open('x', encoding='utf-8') as f:
            json.dump(report, f, ensure_ascii=False, indent=2)
    print(json.dumps({k: v for k, v in report.items() if k not in ('records', 'added_records')}))


if __name__ == '__main__':
    main()
