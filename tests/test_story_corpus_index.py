"""Portable corpus inventory with fixed package-format and byte-span fixtures."""
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import parse_evd, text_segments
from compile_native_text_overlay import BINDING, MAGIC, lower as lower_story
from compile_native_ui_text import lower as lower_ui
from export_native_text_edits import story_rows
from index_story_corpus import export, select_samples


def package():
    source_text = '元の文'.encode('cp932') + b'\0'
    headers = (0, 7, 0x11223344, 18, 19)
    evd = (struct.pack('<7I', 1, *headers, len(source_text)) + source_text
           + bytes(4 - len(source_text) % 4) + struct.pack('<3I', 0, 0, 0))
    source = parse_evd(evd).records[0]
    target = ('Так'.encode('cp932') + b'CRCLREIM03' + 'う'.encode('cp932') + b'\xf0\xa0\0')
    prefix = (MAGIC + b''.join(bytes.fromhex(BINDING[k]) for k in ('elf_sha256', 'rpk_sha256', 'index_sha256'))
              + struct.pack('<4I', 1, 1, 27, len(evd)) + hashlib.sha256(evd).digest() + evd
              + struct.pack('<5I', 27, 0, source.text_offset, len(source.raw), len(target))
              + hashlib.sha256(source.raw).digest() + target)
    return prefix + hashlib.sha256(prefix).digest(), source, target


def test_index_reports_identity_and_features_without_claiming_layout():
    blob, source, target = package()
    stream = io.StringIO()
    summary = export(blob, stream, sample=True)
    row = json.loads(stream.getvalue())
    assert row['id'] == 'Event/27.evd:dialogue/0'
    assert row['source'] == {'resource': 'Event/27.evd', 'offset': source.text_offset,
                             'bytes_including_nul': len(source.raw), 'header_words': list(source.metadata),
                             'sha256': hashlib.sha256(source.raw).hexdigest(),
                             'text_cp932': '元の文'}
    assert row['target']['text'] == 'Так\n⟦IM03⟧う…'
    assert row['target']['features'] == ['color', 'image', 'newline', 'russian_glyph', 'stock_cp932_glyph']
    assert [c['wire'] for c in row['target']['controls']] == ['CR', 'CLRE', 'IM03']
    assert [c['offset'] for c in row['target']['controls']] == [6, 8, 12]
    assert row['target']['sha256'] == hashlib.sha256(target).hexdigest()
    assert row['evidence'] == 'indexed_only'
    assert summary['package_rows'] == summary['indexed_rows'] == summary['events'] == 1
    assert summary['kinds'] == {'dialogue': 1}
    assert summary['coverage_bands'] == {'opening_000_060': 1}
    assert summary['samples']['distinct_ids'] == [row['id']]
    case = summary['samples']['by_band']['opening_000_060']
    assert case['short_plain'] is None and case['authored_cr'] == row['id']
    assert case['controls']['image'] == row['id'] and case['controls']['vibration'] is None
    assert list(story_rows(blob)) == [(row['id'], source.raw, target, False)]


@pytest.mark.parametrize('bad_digest', (True, False))
def test_cli_refuses_partial_index_on_error(tmp_path, bad_digest):
    blob, _, _ = package()
    binary, output = tmp_path / 'test.at1ru', tmp_path / 'index.jsonl'
    binary.write_bytes(blob[:-1] + bytes((blob[-1] ^ 1,)) if bad_digest else blob)
    command = [sys.executable, ROOT / 'tools/index_story_corpus.py', binary, output]
    if not bad_digest:
        command += ['--id', 'Event/999.evd:dialogue/99']
    result = subprocess.run(command, capture_output=True, text=True, timeout=15)
    assert result.returncode != 0 and not output.exists()
    assert ('checksum drift' if bad_digest else 'unknown package IDs') in result.stderr


@pytest.mark.parametrize('dash', ('―', '—', '–'))
def test_translated_punctuation_keeps_stock_dash_but_not_centred_ellipsis(dash):
    # Retail ellipsis remains in the source witness. The translated version
    # uses one private baseline glyph, not a series of three reveal steps.
    source = text_segments('前…CLRE後…')
    source_bytes = '前…CLRE後…'.encode('cp932')
    jp_mark, western_mark, jp_dash, hyphen = b'\x81\x63', b'\xf0\xa0', b'\x81\x5c', b'\xf0\x4d'
    pairs = {jp_mark, jp_dash}
    translated = [{'kind': 'text', 'text': '…да'}, source[1],
                  {'kind': 'text', 'text': f'а-б{dash}в…'}]
    assert lower_story(source, translated, pairs) == (
        western_mark + 'да'.encode('cp932') + b'CLRE' + 'а'.encode('cp932') + hyphen
        + 'б'.encode('cp932') + jp_dash + 'в'.encode('cp932') + western_mark + b'\0'
    )
    assert source_bytes.count(jp_mark) == 2
    assert lower_ui(f'…IM04а-б{dash}в…', pairs) == (
        western_mark + b'IM04' + 'а'.encode('cp932') + hyphen + 'б'.encode('cp932')
        + jp_dash + 'в'.encode('cp932') + western_mark + b'\0'
    )


def test_sampler_stratifies_and_is_stable_when_input_order_changes():
    shapes = [
        (24, 'Event/62.evd:dialogue/1', frozenset({'russian_glyph'})),
        (26, 'Event/64.evd:dialogue/1', frozenset({'russian_glyph'})),
        (24, 'Event/61.evd:dialogue/1', frozenset({'russian_glyph'})),
        (58, 'Event/65.evd:dialogue/0', frozenset({'russian_glyph', 'newline'})),
        (86, 'Event/66.evd:dialogue/1', frozenset({'russian_glyph', 'newline', 'image'})),
    ]
    first = select_samples({'evd_00xx': shapes, 'evd_01xx': []})
    assert first == select_samples({'evd_01xx': [], 'evd_00xx': list(reversed(shapes))})
    case = first['by_band']['evd_00xx']
    assert case['short_plain'] == 'Event/61.evd:dialogue/1'
    assert case['ordinary_plain'] == 'Event/62.evd:dialogue/1'
    assert case['authored_cr'] == 'Event/65.evd:dialogue/0'
    assert case['long'] == case['controls']['image'] == 'Event/66.evd:dialogue/1'
    assert len(first['distinct_ids']) == 4
    assert first['by_band']['evd_01xx']['long'] is None
