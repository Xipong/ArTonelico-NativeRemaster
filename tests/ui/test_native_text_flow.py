"""The independent planner and its real RAM-to-token dialogue consumer."""
import hashlib
import json
import sys
import unittest

from ui_component import ModelTests, NativeProgram, ROOT, native_case, run_native, text_program

sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import text_segments
import compile_native_text_overlay as story
from export_native_text_edits import story_records


class NativeTextFlow(ModelTests):
    program = (text_program('native_text_flow_cpu'),
               text_program('native_text_flow_consumer', 'native/at1_story_controls.cpp'))
    test_flow_and_dialogue_consumer = native_case(timeout=15)


def test_retained_opening_dialogue_layouts(tmp_path):
    """Current campaign text, retained source EVDs, three modelled shapes; no visual-quality gate."""
    elf = ROOT / 'game-data/boot.elf'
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


if __name__ == '__main__':
    unittest.main()
