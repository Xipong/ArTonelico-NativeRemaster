#!/usr/bin/env python3
"""Compile source-bound dialogue and choices into an AT1RU04 story package."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import artonelico_resources as resources

BINDING = {
    "serial": "SLPS_256.04",
    "elf_sha256": "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15",
    "rpk_sha256": "d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784",
    "index_sha256": "d48a70e04ab8020748684f547d0bfe8f1b8307d4f6c4ca9690221479e41a353c",
}
RUSSIAN = ''.join(chr(i) for i in range(0x410, 0x450)) + 'Ёё'
MAGIC = b'AT1RU04\0'
# Source table 0x58ddb0, ELF-bound; native helper compares the NEXT two bytes.
KINSOKU = {bytes.fromhex(x) for x in ('8141','8142','8166','8168','816a','816c','816e','8170','8172','8174','8176','8178','817a','8148','8149')}
SAFE_CONTROLS = (b'CR', b'CLBK', b'CLRE', b'CLGR', b'CLBL', b'CLNR', b'CLR1', b'CLG1', b'CLP1')
ASCII_SPECIAL = {' ': '\u3000', '\"': '”', "'": '’', '-': '―', '–': '―', '—': '―', '«': '“', '»': '”', '„': '“'}
# Native glyph domain. Never put single-byte text into the source command
# parser or replace original glyph identities.
VIRTUAL_ASCII = {chr(0x20+i): chr(0xe000+i).encode('cp932', errors='strict') for i in range(95)}
assert all(len(pair) == 2 and pair.decode('cp932', errors='strict') == chr(0xe000+i)
           for i, pair in enumerate(VIRTUAL_ASCII.values()))
# Keep ASCII95 API stable for UI/name consumers. The Western ellipsis is
# distinct from Japanese U+2026/8163; native FontList has no № glyph.
VIRTUAL_PUNCTUATION = {'…': b'\xf0\xa0', '№': b'\xf0\xa1'}
# Opt-in story extension; keep the UI compiler's punctuation domain unchanged.
VIRTUAL_DIALOGUE_QUOTES = {'«': b'\xf0\xa4', '»': b'\xf0\xa5',
                           '„': b'\xf0\xa6', '“': b'\xf0\xa7'}
VIRTUAL_PAIRS = (frozenset(VIRTUAL_ASCII.values()) | frozenset(VIRTUAL_PUNCTUATION.values()) |
                 frozenset(VIRTUAL_DIALOGUE_QUOTES.values()))


def validate_virtual_font_domain(font_pairs):
    if VIRTUAL_PAIRS & font_pairs:
        raise ValueError('virtual ASCII collision with bound main FontList')


def ordinary_pair(raw, offset):
    return (0x81 <= raw[offset] <= 0x9f or 0xe0 <= raw[offset] <= 0xfc) and (
        0x40 <= raw[offset+1] <= 0xfc and raw[offset+1] != 0x7f)


def ordinary_run(raw):
    return len(raw) > 0 and len(raw) % 2 == 0 and all(ordinary_pair(raw, i) for i in range(0, len(raw), 2))


def choice_literal(source):
    """Only the two witnessed complete choice shapes, never a raw ASCII grammar."""
    if len(source) < 4 or source[-1] != 0:
        return b''
    if source[:2] == b'DP' and ordinary_run(source[2:-1]):
        return b'DP'
    if source[-2] in b'1234' and ordinary_run(source[:-2]):
        return bytes(source[-2:-1])
    return b''


def choice_literal_wire(literal):
    return b''.join(VIRTUAL_ASCII[chr(c)] for c in literal)


def choice_edit_bounds(target, literal):
    """Verified literal edges stay outside the editable (and control) body."""
    if not literal:
        return 0, len(target)-1
    wire = choice_literal_wire(literal)
    if len(target) < len(wire)+3 or target[-1] != 0:
        raise ValueError('protected choice literal edge/body changed')
    start, end = (len(wire), len(target)-1) if literal == b'DP' else (0, len(target)-1-len(wire))
    edge = target[:start] if start else target[end:-1]
    if edge != wire or not ordinary_run(target[start:end]):
        raise ValueError('protected choice literal edge/body changed')
    return start, end


# Source-authenticated story controls, mirrored by at1_story_controls.
# These descriptors are from the bound ELF, not font metrics (guest fixed units).
STORY_IMAGES = {i: (320, 352) for i in (0x00, 0x02, 0x03, 0x22, 0x23)}
STORY_IMAGE_TOKENS = tuple((f'IM{i:02X}'.encode('ascii'), 'image', i) for i in STORY_IMAGES)
# 1334e8: hexadecimal suffix, then floor(value * 100 / 32). Only the
# campaign's witnessed variants, not a general SCxx/ASCII grammar.
STORY_SCALE_TOKENS = tuple((f'SC{i:02X}'.encode('ascii'), 'scale', i * 100 // 32)
                           for i in (0x15, 0x25, 0x30, 0x50))
# 13398c, with the story object's verified global X=100. Each protected
# Hymmnos run stops at the first high byte or NUL, not at an inserted CR.
STORY_ALT_ADVANCES = {b'#1MULE_TEIWAZ_ARTONELICO': 3712,
                      b'#1MISYA_FEHU_EOLIA_ARTONELICO': 4384}


def story_control(raw, offset=0):
    """Return (kind, consumed, parameter), or refuse before any native call.

    CS30 is NOT SC30: classifier 132fec returns ordinary/-1 twice, consumed2
    each time. Admit only this exact inherited run; never general ASCII text.
    """
    if not 0 <= offset < len(raw):
        raise ValueError('unsupported geometry/control before native measurement')
    for token in SAFE_CONTROLS:
        if raw.startswith(token, offset):
            return ('newline' if token == b'CR' else 'color', len(token), 0)
    if raw[offset] == ord('#'):
        for token, advance in STORY_ALT_ADVANCES.items():
            end = offset + len(token)
            if raw.startswith(token, offset) and end < len(raw) and (raw[end] == 0 or raw[end] >= 128):
                return 'alternate_font', len(token), advance
    for token, kind, value in (*STORY_IMAGE_TOKENS, *STORY_SCALE_TOKENS,
                               (b'VB15', 'vibration', 0x15),
                               (b'CS30', 'legacy_ascii', 2),
                               (b'1X', 'scale', 100)):
        if raw.startswith(token, offset):
            return kind, len(token), value
    raise ValueError('unsupported geometry/control before native measurement')


def layout(raw, columns, *, d=352, scale_x=100):
    """Mirror measure 132bc0..132cb0 AND ordinary draw 132150..1321a8.
    Draw also wraps at final NUL; measure does not. Both suppress before CR or
    the next kinsoku pair. A trailing CR advances the line. Runtime layout
    uses the active text box dimensions and scale.
    """
    if (not 1 <= columns <= 255
            or not 1 <= d <= 65535 or not 1 <= scale_x <= 65535
            or not raw or raw[-1] != 0 or b'\0' in raw[:-1]):
        raise ValueError('native layout/NUL contract')
    line = col = glyphs = 0
    i = 0

    def ordinary():
        nonlocal line, col, glyphs, i
        glyphs += 1
        col += 1
        i += 2
        if col >= columns and raw[i:i+2] not in KINSOKU and raw[i:i+2] != b'CR':
            # The stricter draw bound also covers native measure's NUL special case.
            line += 1
            col = 0
        if glyphs > 255:
            raise ValueError('native uint8 glyph capacity 255 exceeded')
        if line >= 20:
            raise ValueError('native line capacity 20 exceeded (index 20)')

    while i < len(raw)-1:
        if raw[i] >= 128:
            if i+2 >= len(raw) or not ordinary_pair(raw, i):
                raise ValueError('invalid ordinary native pair')
            ordinary()
        else:
            kind, consumed, parameter = story_control(raw, i)
            if kind == 'legacy_ascii':
                # Native fallback consumes CS and 30 as two ordinary slots,
                # including each slot's own wrap decision. Preserve that quirk.
                ordinary()
                ordinary()
            else:
                i += consumed
                if kind == 'newline':
                    line += 1
                    col = 0
                elif kind == 'image':
                    # 1334c8: no ordinary total increment, no immediate wrap.
                    col += (STORY_IMAGES[parameter][0] * scale_x // 100) // d
                elif kind == 'alternate_font':
                    col += parameter // d  # global X, unaffected by SC/1X
                elif kind == 'scale':
                    scale_x = parameter
        if line >= 20:
            raise ValueError('native line capacity 20 exceeded (index 20)')
    return {'glyphs': glyphs, 'max_line_index': line, 'columns': columns}

MAX_EVD = 1 << 20
MAX_JSON = 64 << 20
MAX_PACKAGE = 64 << 20
MAX_TARGETS = 1 << 15  # Host index, not a guest-RAM budget.
MAX_EVENTS = 2805        # Number of members in the bound retail ELF index.


def unique_object(pairs):
    result = {}
    for k, v in pairs:
        if k in result:
            raise ValueError('duplicate JSON key: ' + k)
        result[k] = v
    return result


def load_json(path: Path, limit=MAX_JSON):
    if path.stat().st_size > limit:
        raise ValueError('JSON bound exceeded')
    return json.loads(path.read_text(encoding='utf-8'), object_pairs_hook=unique_object,
                      parse_constant=lambda x: (_ for _ in ()).throw(ValueError('nonfinite JSON')))


def exact_keys(obj, keys, label):
    if not isinstance(obj, dict) or set(obj) != set(keys):
        raise ValueError('invalid schema: ' + label)


def typed_nested_quotes(segments):
    # The same U+201C is a Russian inner closing quote and an English opener.
    # Preserve it only in an explicitly balanced Russian nesting pattern, not
    # by substituting the retail pair or guessing from translated bytes.
    nesting = 0
    inner = cyrillic = False
    for seg in segments:
        if seg['kind'] == 'opaque_ascii':
            raw = bytes.fromhex(seg['hex'])
            at = 0
            while at < len(raw):
                try:
                    kind, length, _ = story_control(raw + b'\0', at)
                except ValueError:
                    return False
                if kind not in ('newline', 'color'):
                    return False
                at += length
            continue
        for ch in seg['text']:
            if ch in VIRTUAL_DIALOGUE_QUOTES:
                required, updated = {'«': (0, 1), '„': (1, 2), '“': (2, 1), '»': (1, 0)}[ch]
                if nesting != required:
                    return False
                nesting = updated
                inner |= ch == '„'
            elif ch not in VIRTUAL_ASCII and ch not in VIRTUAL_PUNCTUATION and ch not in RUSSIAN and ch != '\u2028':
                return False
            cyrillic |= ch in RUSSIAN
    return nesting == 0 and inner and cyrillic


def lower(source_segments, target_segments, font_pairs, *, choice_source=b'', preserve_nested_quotes=False):
    validate_virtual_font_domain(font_pairs)
    literal = choice_literal(choice_source)
    cleaned = resources.validate_segments(source_segments, target_segments)
    # Do not move a protected control boundary relative to typed text segments.
    if [s['kind'] for s in cleaned] != [s['kind'] for s in source_segments]:
        raise ValueError('protected segment boundary changed')
    typed = preserve_nested_quotes and not choice_source and typed_nested_quotes(cleaned)
    parts = []
    for seg in cleaned:
        if seg['kind'] == 'opaque_ascii':
            raw = bytes.fromhex(seg['hex'])
            if literal and raw == literal:
                parts.append(choice_literal_wire(literal))
                continue
            # Preserve only the observed protected inline Hymmnos spans; do
            # not accept a new bank directive or infer another font grammar.
            if raw not in STORY_ALT_ADVANCES and (b'F' in raw or b'#' in raw):
                raise ValueError('unproved bank/alternate-font control (F/#)')
            parts.append(raw)
        else:
            for ch in seg['text']:
                if ch == '\u2028':
                    parts.append(b'CR')
                    continue
                if typed and ch in VIRTUAL_DIALOGUE_QUOTES:
                    parts.append(VIRTUAL_DIALOGUE_QUOTES[ch])
                    continue
                if ch in VIRTUAL_PUNCTUATION:
                    parts.append(VIRTUAL_PUNCTUATION[ch])
                    continue
                if ch in VIRTUAL_ASCII:
                    parts.append(VIRTUAL_ASCII[ch])
                    continue
                # Reserved PUA is a wire code, not supported authored Unicode.
                if 0xe000 <= ord(ch) < 0xe000+97:
                    raise ValueError('reserved virtual ASCII scalar in authored text')
                ch = ASCII_SPECIAL.get(ch, ch)
                pair = ch.encode('cp932', errors='strict')
                if len(pair) != 2 or pair.decode('cp932', errors='strict') != ch:
                    raise ValueError('not a strict roundtrip two-byte CP932 scalar')
                if ch not in RUSSIAN and pair not in font_pairs:
                    raise ValueError('source character absent from bound main FontList')
                parts.append(pair)
    raw = b''.join(parts) + b'\0'
    layout(raw, 13)  # narrowest standard slot; actual T+30 rechecked before publication
    choice_edit_bounds(raw, literal)
    return raw


def font_pairs(elf):
    raw = elf[0x545ef0:0x545ef0 + 4558]
    if hashlib.sha256(raw).hexdigest() != '5ea5c0a054f82f5e61a58d6473093db3bb2045b84e028071a3246dc963e93dca':
        raise ValueError('FontList binding drift')
    pairs = {raw[i:i+2] for i in range(0, len(raw), 2)}
    validate_virtual_font_domain(pairs)
    return pairs


def compile_package(source, catalog, overlay, *, events=None, preserve_nested_quotes=False):
    if source.binding != BINDING or catalog.get('binding') != BINDING:
        raise ValueError('unsupported retail source/catalog binding')
    exact_keys(catalog, ('format', 'binding', 'resources', 'records', 'excluded'), 'catalog')
    if catalog['format'] != resources.CATALOG_FORMAT:
        raise ValueError('catalog format')
    rows = {r['id']: r for r in catalog['records']}
    if len(rows) != len(catalog['records']):
        raise ValueError('duplicate catalog record ID')
    entries = {r['name']: r for r in catalog['resources']}
    if len(entries) != len(catalog['resources']):
        raise ValueError('duplicate catalog resource ID')
    exact_keys(overlay, ('format', 'binding', 'targets'), 'typed overlay')
    targets = resources.compile_overlay(catalog, overlay)['targets']
    if events is not None:
        names = {f'Event/{event}.evd' for event in events}
        targets = {key: value for key, value in targets.items() if value['resource'] in names}
        missing = names - {value['resource'] for value in targets.values()}
        if missing:
            raise ValueError('no translated rows for requested event(s): ' + ', '.join(sorted(missing)))
    if len(targets) > MAX_TARGETS:
        raise ValueError(f'V4 packages admit up to {MAX_TARGETS} targets')
    out = bytearray(MAGIC)
    for k in ('elf_sha256', 'rpk_sha256', 'index_sha256'):
        out += bytes.fromhex(BINDING[k])
    count_offset = len(out)
    out += struct.pack('<2I', 0, 0)
    row_out = bytearray()
    cached_events = {}
    emitted_events = set()
    emitted = 0
    pairs = None
    source_entries = {entry.name: entry for entry in source.entries}
    for key, target in targets.items():
        row = rows[key]
        exact_keys(row, ('id', 'resource', 'record', 'kind', 'resource_sha256', 'source_sha256',
                         'header_words', 'text_offset', 'raw_hex', 'source_text', 'display_nfkc', 'segments'),
                   'selected catalog record')
        m = re.fullmatch(r'Event/(0|[1-9][0-9]*)\.evd:(dialogue/(0|[1-9][0-9]*)|choice/(0|[1-9][0-9]*)/(0|[1-9][0-9]*))', key)
        if not m or int(m[1]) > 0x7fffffff:
            raise ValueError('expected a source-bound dialogue or choice ID')
        event = int(m[1]); record_key = m[2]
        if m[3] is not None:
            ordinal = int(m[3]); expected_kind = 'dialogue'
            if ordinal > 0x7fffffff: raise ValueError('dialogue ordinal bound')
        else:
            group, option = int(m[4]), int(m[5])
            if group >= 20 or option >= 9: raise ValueError('native choice group/option bound')
            ordinal = 0x80000000 | (group << 16) | option
            expected_kind = 'choice'
        name = 'Event/%d.evd' % event
        if event not in cached_events:
            entry = source_entries.get(name)
            if entry is None:
                raise ValueError('source event missing')
            raw = source.read(entry)
            if len(raw) > MAX_EVD:
                raise ValueError('EVD bound exceeded')
            evd = resources.parse_evd(raw)
            event_hash = resources.digest(raw)
            expected = {'name': name, 'sha256': event_hash, 'size': entry.size,
                        'sector': entry.sector, 'records': len(evd.records),
                        'command_sha256': [resources.digest(b) for b in evd.command_blocks]}
            records = {r.key: r for r in evd.records}
            cached_events[event] = raw, event_hash, expected, records
        else:
            raw, event_hash, expected, records = cached_events[event]
        record = records.get(record_key)
        if record is None:
            raise ValueError('dialogue ordinal absent')
        if (row['resource'] != name or row['record'] != record.key or row['kind'] != expected_kind
                or row['resource_sha256'] != event_hash
                or row['source_sha256'] != resources.digest(record.raw)
                or row['raw_hex'] != record.raw.hex() or row['text_offset'] != record.text_offset
                or row['header_words'] != list(record.metadata) or row['source_text'] != record.text
                or row['segments'] != resources.text_segments(record.text)):
            raise ValueError('catalog record/source bytes drift')
        if entries.get(name) != expected:
            raise ValueError('catalog resource/source drift')
        # Authenticate omitted no-op records too; unchanged credits stay with
        # the original consumer. The two choice shapes still need safe glyphs.
        choice_source = record.raw if expected_kind == 'choice' else b''
        if target['segments'] == row['segments'] and not choice_literal(choice_source):
            continue
        try:
            # Dialogue and generation-bound UI choices share the private glyph
            # domain; original EVD/FontList pairs are never rewritten.
            if pairs is None:
                pairs = font_pairs(source.executable.read_bytes())
            target_raw = lower(row['segments'], target['segments'], pairs,
                               choice_source=choice_source, preserve_nested_quotes=preserve_nested_quotes)
        except (ValueError, UnicodeError) as exc:
            raise ValueError(key + ': ' + str(exc)) from exc
        if len(target_raw) > 4096:
            raise ValueError('target length bound exceeded')
        source_hash = bytes.fromhex(resources.digest(record.raw))
        record_fields = event, ordinal, record.text_offset, len(record.raw), len(target_raw)
        first = event not in emitted_events
        event_bytes = 40 + len(raw) if first else 0
        if len(out) + len(row_out) + event_bytes + 52 + len(target_raw) + 32 > MAX_PACKAGE:
            raise ValueError('native package 64 MiB bound exceeded')
        if first:
            if len(emitted_events) >= MAX_EVENTS:
                raise ValueError('V4 event table count bound')
            out += struct.pack('<2I', event, len(raw)) + bytes.fromhex(event_hash) + raw
            emitted_events.add(event)
        row_out += struct.pack('<5I', *record_fields) + source_hash + target_raw
        emitted += 1
    struct.pack_into('<I', out, count_offset, emitted)
    struct.pack_into('<I', out, count_offset + 4, len(emitted_events))
    out += row_out
    if len(out)+32 > MAX_PACKAGE:
        raise ValueError("native package 64 MiB bound exceeded")
    out += hashlib.sha256(out).digest()
    return bytes(out)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sources = p.add_mutually_exclusive_group(required=True)
    sources.add_argument('--source', type=Path, help='Read-only extracted disc root')
    sources.add_argument('--installed-game-data', type=Path,
                         help='Native PLAYER game-data with boot.elf and assets/rpk (Linux/WSL)')
    p.add_argument('--catalog', type=Path, required=True)
    p.add_argument('--overlay', type=Path, required=True)
    p.add_argument('--event', type=int, action='append', help='Compile selected event number(s) from a larger overlay')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--preserve-nested-quotes', action='store_true',
                   help='Experimental typed Russian nested quotes; requires supported proportional PLAYER')
    a = p.parse_args()
    if a.event is not None and any(not 0 <= event <= 0x7fffffff for event in a.event):
        p.error('--event must be in 0..2147483647')
    if a.output.exists():
        p.error('refusing existing output')
    source = (resources.InstalledSource(a.installed_game_data) if a.installed_game_data
              else resources.Source(a.source))
    blob = compile_package(source, load_json(a.catalog), load_json(a.overlay),
                           events=a.event, preserve_nested_quotes=a.preserve_nested_quotes)
    a.output.parent.mkdir(parents=True, exist_ok=True)
    with a.output.open('xb') as f:
        f.write(blob)
    print(json.dumps({'package_sha256': resources.digest(blob), 'size': len(blob),
                      'font_verified': False, 'scope': 'immutable-dialogue-presentation-v4'}))


if __name__ == '__main__':
    main()
