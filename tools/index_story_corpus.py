#!/usr/bin/env python3
"""Index actual Russian story package records as UTF-8 JSONL for human/agent review.

This is source evidence only: neither a layout simulator nor a quality score.
Use an authenticated runtime export separately for measured rows and pictures.
Outputs may contain original retail dialogue: keep them outside the repository.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
from shutil import copyfileobj
from tempfile import TemporaryFile

from compile_native_text_overlay import (
    BINDING, MAX_PACKAGE, RUSSIAN, DIALOGUE_QUOTES, VIRTUAL_PAIRS, story_control,
)
from export_native_text_edits import EDITABLE, story_records


OWNED = VIRTUAL_PAIRS | frozenset(DIALOGUE_QUOTES.values()) | frozenset(scalar.encode('cp932') for scalar in RUSSIAN)


def decoded_target(raw: bytes) -> dict:
    """Decode owned wire glyphs; structurally retain the original commands."""
    if not raw or raw[-1] != 0 or b'\0' in raw[:-1]:
        raise ValueError('target has no exact NUL-terminated span')
    cursor = 0
    text = []
    controls = []
    flags = set()
    glyphs = 0
    while cursor < len(raw) - 1:
        if raw[cursor] >= 128:
            pair = raw[cursor:cursor + 2]
            if len(pair) != 2 or cursor + 2 >= len(raw):
                raise ValueError('truncated target glyph')
            scalar = EDITABLE.get(pair)
            if scalar is None:
                scalar = pair.decode('cp932', errors='strict')
            if pair not in OWNED:
                flags.add('stock_cp932_glyph')
            if scalar in RUSSIAN:
                flags.add('russian_glyph')
            text.append(scalar)
            cursor += 2
            glyphs += 1
        else:
            kind, size, parameter = story_control(raw, cursor)
            token = raw[cursor:cursor + size].decode('ascii')
            flags.add(kind)
            controls.append({'offset': cursor, 'kind': kind, 'wire': token, 'parameter': parameter})
            if kind == 'newline':
                text.append('\n')
            elif kind in {'image', 'alternate_font', 'legacy_ascii'}:
                # A non-text anchor stays apparent without pretending to know
                # what sprite, fallback ink, or alternative font is drawn.
                text.append(f'⟦{token}⟧')
            cursor += size
    return {'text': ''.join(text), 'pair_count': glyphs, 'controls': controls,
            'features': sorted(flags)}


def record(row) -> dict:
    item = decoded_target(row.translated)
    item.update(sha256=hashlib.sha256(row.translated).hexdigest(),
                bytes_including_nul=len(row.translated))
    return {
        'id': row.id,
        'evidence': 'indexed_only',
        'kind': row.source.kind,
        'event': row.event,
        'coverage_band': 'opening_000_060' if row.event <= 60 else f'evd_{row.event // 100:02d}xx',
        'source': {
            'resource': f'Event/{row.event}.evd',
            'offset': row.source.text_offset,
            'bytes_including_nul': len(row.source.raw),
            'sha256': hashlib.sha256(row.source.raw).hexdigest(),
            'header_words': list(row.source.metadata),
            'text_cp932': row.source.text,
        },
        'target': item,
    }


SAMPLE_CONTROL_KINDS = ('color', 'image', 'scale', 'alternate_font', 'legacy_ascii', 'vibration')


def select_samples(bands: dict) -> dict:
    """Rank by source shape and ID, not wording or how well a line wraps."""
    by_band = {}
    for band, records in sorted(bands.items()):
        # Candidate tuple: ordinary-pair count, exact ID, real token features.
        ranked = sorted(records, key=lambda row: (row[0], row[1]))
        plain = [row for row in ranked if row[2] == {'russian_glyph'}]
        authored = [row for row in ranked if row[2] == {'russian_glyph', 'newline'}]
        with_cr = [row for row in ranked if 'newline' in row[2]]

        def pick(rows, rank):
            return rows[rank(len(rows))][1] if rows else None

        def middle(size):
            return (size - 1) // 2

        by_band[band] = {
            'short_plain': pick(plain, lambda _: 0),
            'ordinary_plain': pick(plain, middle),
            'long': pick(ranked, lambda size: size - 1),
            'authored_cr': pick(authored or with_cr, middle),
            'stock_cp932': pick([row for row in ranked if 'stock_cp932_glyph' in row[2]], middle),
            'controls': {
                kind: pick([row for row in ranked if kind in row[2]], middle)
                for kind in SAMPLE_CONTROL_KINDS
            },
        }
    ids = {key for band in by_band.values()
           for key in (*[v for k, v in band.items() if k != 'controls'], *band['controls'].values())
           if key is not None}
    return {'distinct_ids': sorted(ids), 'by_band': by_band}


def export(package: bytes, stream, ids=(), *, sample=False) -> dict:
    requested = set(ids)
    if len(requested) != len(ids):
        raise ValueError('duplicate requested ID')
    matched = set()
    kinds, bands, features = Counter(), Counter(), Counter()
    events = set()
    candidates = {}
    total = 0
    for row in story_records(package):
        total += 1
        if requested and row.id not in requested:
            continue
        try:
            item = record(row)
        except (ValueError, UnicodeError) as exc:
            raise ValueError(f'{row.id}: {exc}') from exc
        matched.add(row.id)
        kinds[item['kind']] += 1
        bands[item['coverage_band']] += 1
        features.update(item['target']['features'])
        events.add(row.event)
        if sample:
            band = candidates.setdefault(item['coverage_band'], [])
            if row.source.kind == 'dialogue' and 'russian_glyph' in item['target']['features']:
                band.append((item['target']['pair_count'], row.id, frozenset(item['target']['features'])))
        stream.write(json.dumps(item, ensure_ascii=False, separators=(',', ':')) + '\n')
    if missing := requested - matched:
        raise ValueError('unknown package IDs: ' + ', '.join(sorted(missing)))
    summary = {
        'format': 'at1-story-corpus-index-v1',
        'package_sha256': hashlib.sha256(package).hexdigest(), 'retail_binding': BINDING,
        'package_rows': total, 'indexed_rows': len(matched), 'events': len(events),
        'kinds': dict(kinds), 'coverage_bands': dict(bands), 'structural_features': dict(features),
        'coverage_note': 'Bands are file IDs, not VM order or game phases. No layout or rendering was measured.',
    }
    if sample:
        summary['samples'] = select_samples(candidates)
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path, help='Compiled AT1RU04 (not an .at1text edits file)')
    parser.add_argument('output', type=Path, help='New UTF-8 JSONL file in a private scratch directory')
    parser.add_argument('--id', action='append', default=[], help='Filter by exact stable ID (repeatable)')
    parser.add_argument('--sample', action='store_true', help='Add per-band structural sample IDs to the JSON summary')
    args = parser.parse_args()
    try:
        with args.package.open('rb') as source:
            package = source.read(MAX_PACKAGE + 1)
        # Finish package validation and selected-row decoding before
        # publishing. A failed parse must not leave a partial index.
        with TemporaryFile(mode='w+', encoding='utf-8', newline='\n') as scratch:
            summary = export(package, scratch, args.id, sample=args.sample)
            scratch.seek(0)
            with args.output.open('x', encoding='utf-8', newline='\n') as file:
                copyfileobj(scratch, file)
    except (OSError, ValueError, UnicodeError) as exc:
        parser.error(str(exc))
    print(json.dumps(summary, ensure_ascii=False, sort_keys=True))


if __name__ == '__main__':
    main()
