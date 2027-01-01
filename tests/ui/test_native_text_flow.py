"""The independent planner and its real RAM-to-token dialogue consumer."""
import hashlib
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from ui_component import ModelTests, ROOT, native_case, run_native, text_program

sys.path.insert(0, str(ROOT / 'tools'))
import compile_native_text_overlay as story
import compile_campaign_targets as campaign
from export_native_text_edits import export_edits, story_records
from index_story_corpus import decoded_target


class SyntheticSource(story.resources.Source):
    """One synthetic dialogue record with the requested protected CR boundaries."""
    def __init__(self, count):
        raw = b'CR'.join(['ア'.encode('cp932')] * count) + b'\0'
        self.data = (struct.pack('<7I', 1, 0, 0, 0, 0, 0, len(raw)) + raw +
                     bytes(4 - len(raw) % 4) + bytes(12))
        self.binding, self.elf = story.BINDING, b''
        self.entries = [story.resources.Entry('Event/1.evd', 0, len(self.data))]

    def read(self, entry):
        return self.data


FONT = {'ア'.encode('cp932'), b'\x81\x67', b'\x81\x68'}


def compiled(parts, **options):
    source = SyntheticSource(len(parts))
    catalog = source.catalog()
    row, = catalog['records']
    overlay = campaign.story_overlay(catalog, {
        'format': campaign.STORY_FORMAT, 'binding': story.BINDING,
        'targets': {row['id']: {'source_sha256': row['source_sha256'], 'parts': parts}},
    })
    with patch.object(story, 'font_pairs', return_value=FONT):
        return story.compile_package(source, catalog, overlay, **options)


class NestedQuoteCompiler(unittest.TestCase):
    def test_explicit_roles_only(self):
        def text(value):
            return {'kind': 'text', 'text': value}

        value = '«Имя „внутри“, да»'
        source = [text('ア')]
        for unsafe in (value + 'ア', '«Имя „внутри», да»', '“Hello world”', '«Да»', '«abc „word“»'):
            self.assertEqual(story.lower(source, [text(unsafe)], FONT, preserve_nested_quotes=True),
                             story.lower(source, [text(unsafe)], FONT))
        for control in ('IM00', 'SC30', '#1MISYA_FEHU_EOLIA_ARTONELICO', 'CLRE'):
            token = {'kind': 'opaque_ascii', 'hex': control.encode().hex()}
            original, target = source + [token] + source, [text(value), token, text('Да')]
            wire = story.lower(original, target, FONT, preserve_nested_quotes=True)
            self.assertEqual(wire != story.lower(original, target, FONT), control == 'CLRE')
            self.assertIn(control.encode(), wire)
        self.assertEqual(story.lower(source, [text(value)], FONT, preserve_nested_quotes=True,
                                     choice_source=b'\x83\x41\0'), story.lower(source, [text(value)], FONT))
        self.assertTrue(story.VIRTUAL_PAIRS.isdisjoint(story.DIALOGUE_QUOTES.values()))
        for pair in story.DIALOGUE_QUOTES.values():
            with self.assertRaisesRegex(ValueError, 'collision'):
                story.lower(source, [text(value)], FONT | {pair}, preserve_nested_quotes=True)
            with self.assertRaisesRegex(ValueError, 'reserved'):
                story.lower(source, [text(pair.decode('cp932'))], FONT | {pair}, preserve_nested_quotes=True)

    def test_mixed_or_reversed_roles_rejected_on_export(self):
        package = compiled({'0': '«Имя „внутри“»'}, preserve_nested_quotes=True)
        for wrong in (b'\x81\x67', b'\xf0\xa5'):
            body = package[:-32].replace(b'\xf0\xa7', wrong)
            with self.assertRaisesRegex(ValueError, 'invalid typed dialogue quotes'):
                export_edits(body + hashlib.sha256(body).digest())


class NativeTextFlow(ModelTests):
    program = (text_program('native_text_flow_cpu'),
               text_program('native_text_flow_consumer', 'native/at1_story_controls.cpp'))
    test_flow_and_dialogue_consumer = native_case(timeout=15)

    def test_nested_campaign_parts_roundtrip(self):
        # Read the real authored Unicode parts. The envelope and CRs are
        # synthetic, not a claim about the original Japanese EVD controls.
        targets = story.load_json(ROOT / 'localization/ru-campaign/story.targets.json')['targets']
        for key in ('Event/511.evd:dialogue/3', 'Event/508.evd:dialogue/1'):
            parts = targets[key]['parts']
            for typed in (False, True):
                with self.subTest(key=key, typed=typed), TemporaryDirectory() as tmp:
                    package = compiled(parts, **({'preserve_nested_quotes': True} if typed else {}))
                    row, = story_records(package)
                    exported = export_edits(package)
                    expected = list(parts.values())
                    if not typed:
                        expected = [s.translate(str.maketrans('«„»', '““”')) for s in expected]
                    self.assertEqual(decoded_target(row.translated)['text'], '\n'.join(expected))
                    self.assertEqual([line.split('\t', 2)[2] for line in exported.splitlines()
                                      if line.startswith('Event/')], expected)
                    pairs = [row.translated[i:i+2] for i in range(0, len(row.translated)-1, 2)]
                    self.assertEqual([p for p in pairs if p in story.DIALOGUE_QUOTES.values() or p in FONT],
                                     [bytes.fromhex(code) for code in (('f0a4','f0a6','f0a7','f0a5') if typed else
                                                                      ('8167','8167','8167','8168'))])
                    paths = [Path(tmp) / name for name in ('package', 'edits', 'source', 'wire')]
                    for path, data in zip(paths, (package, exported.encode(), row.source.raw, row.translated)):
                        path.write_bytes(data)
                    run_native(self.executables[1], *paths, environment=self.environment,
                               expect=('typed exact roundtrip' if typed else 'legacy exact roundtrip',))


if __name__ == '__main__':
    unittest.main()
