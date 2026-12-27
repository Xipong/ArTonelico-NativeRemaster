"""Asset-backed dialogue layout checks against the pinned retail text tables.

The source-only independent planner and RAM consumer stay in test_native_text_flow.
This suite also requires the retained source EVDs and the packaged Mplus font.
"""
import hashlib
import json
import os
from pathlib import Path
import sys

import pytest

from ui_component import NativeProgram, ROOT, run_native

sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import text_segments
import compile_native_text_overlay as story
from export_native_text_edits import story_records


def test_retained_opening_dialogue_layouts(tmp_path):
    """Current campaign text, retained source EVDs, three modelled shapes; no visual-quality gate."""
    explicit = os.environ.get('AT1_ELF')
    elf = Path(explicit) if explicit else ROOT / 'game-data/boot.elf'
    if not explicit and not elf.is_file():
        pytest.skip('requires the pinned retail ELF (AT1_ELF or game-data/boot.elf)')
    assert elf.is_file(), f'ELF not found: {elf}'
    assert hashlib.sha256(elf.read_bytes()).hexdigest() == story.BINDING['elf_sha256']
    font = next(p for p in json.loads((ROOT / 'assets/fonts/profiles.json').read_text())['profiles']
                if p['id'] == 'mplus-rounded-medium')
    source_font = ROOT / font['file']
    assert hashlib.sha256(source_font.read_bytes()).hexdigest() == font['sha256']
    pairs = story.font_pairs(elf.read_bytes())
    targets = json.loads((ROOT / 'localization/ru-campaign/story.targets.json').read_text())['targets']
    source_package = ROOT / 'localization/ru-opening/opening.at1ru'
    corpus = tmp_path / 'opening-source.tsv'
    count = 0
    with corpus.open('w', encoding='ascii') as out:
        for row in story_records(source_package.read_bytes()):
            if row.source.kind != 'dialogue' or row.id not in targets:
                continue
            authored = targets[row.id]
            assert authored['source_sha256'] == hashlib.sha256(row.source.raw).hexdigest()
            source = text_segments(row.source.text)
            replacement = list(source)
            for index, value in authored['parts'].items():
                assert source[int(index)]['kind'] == 'text'
                replacement[int(index)] = {'kind': 'text', 'text': value}
            translated = story.lower(source, replacement, pairs)
            out.write(f'{row.id}\t{row.source.raw.hex()}\t{translated.hex()}\n')
            count += 1
    assert count > 0
    program = NativeProgram(('tests/ui/dialogue_prose_corpus_cpu.cpp', 'native/at1_story_controls.cpp'),
                            ('native', 'tests', 'upstream/runtime/runtime/include'),
                            ('-O1', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                             f'-DAT1_DIALOGUE_MODEL_FONT_SHA256="{font["sha256"]}"'), compiler='g++')
    run_native(program.build(tmp_path / 'corpus'), elf, source_font, corpus,
               expect=(f'{count} records, {count * 3} modelled layouts',), timeout=30)
