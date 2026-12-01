"""Native caption recipe identity and read-only catalog production.

Actual retail source execution is in ui/test_native_caption_source.py; dense
font pixels and catalog validation are in ui/test_native_caption_font.py.
"""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_native_labels as labels


class NativeLabelTests(unittest.TestCase):
    def test_existing_identity_and_native_style_domains(self):
        p, _ = labels.profile()
        self.assertEqual(len(p['labels']), 11)
        source = next(s for s in p['labels'] if s['ja'] == 'ヘルプ')
        r = dict(ja=source['ja'], rect=source['rect'], ru='Справка', render='Справка',
                 fill_rgba=[228,234,248,128], outline_rgba=[42,51,83,128], align='center', padding=1, letter_spacing=0)
        text, values, fill, outline = labels.fields(r, source)
        self.assertEqual(text, 'Справка'); self.assertEqual(values[3], 1)
        self.assertEqual(fill >> 24, 128); self.assertEqual(outline & 255, 42)
        self.assertEqual(labels.fields(dict(r, stroke_width=0.5), source)[1][2], 1)
        for key, value in [('fill_rgba',[1,2,3,255]), ('stroke_width',0.3), ('align','justify'), ('ru','Справка\t')]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                changed = dict(r); changed.pop('render', None); changed[key] = value
                labels.fields(changed, source)

    def test_real_catalog_compiler_keeps_source_inputs(self):
        source_dir=os.environ.get('AT1_LABEL_SOURCE_DIR')
        recipes=os.environ.get('AT1_LABEL_RECIPES')
        rpk=os.environ.get('AT1_LABEL_RPK')
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        if not all((source_dir,recipes,rpk)) or not elf.is_file():
            self.skipTest('exact read-only ELF/RPK/existing recipes required')
        inputs={Path(path):hashlib.sha256(Path(path).read_bytes()).hexdigest()
                for path in (recipes,rpk,elf)}
        with tempfile.TemporaryDirectory() as directory:
            output=Path(directory)/'labels.at1labels'
            report=labels.compile_labels(recipes,source_dir,elf,rpk,output)
            self.assertEqual(report['count'],11)
            self.assertTrue(output.is_file())
        self.assertEqual(inputs,{path:hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs})

if __name__ == '__main__': unittest.main()
