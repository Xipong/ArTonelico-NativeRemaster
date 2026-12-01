"""Native caption recipe identity and read-only catalog production.

Actual retail source execution is in ui/test_native_caption_source.py; dense
font pixels and catalog validation are in ui/test_native_caption_font.py.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_native_labels as labels


class NativeLabelTests(unittest.TestCase):
    def test_texture_delivery_removes_only_native_source_variants(self):
        elf_sha = labels.profile()[0]['elf_sha256']
        body = b'DDS ' + bytes(124)
        rows = []
        sources = ['res/TIM/status/MENU_MOJI.tm2.lzr',
                   'res/TIM/status/MENU_MOJI.tm2.lzr',
                   'res/TIM/battle/A7_RESULT2.tm2.lzr']
        for index, name in enumerate(sources):
            key = f'{index}-0-00000013'
            rows.append(dict(key=key, path=f'textures/{key}.dds', size=len(body),
                             sha256=hashlib.sha256(body).hexdigest(),
                             source={'member_name': name}, text_regions=[{}]))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, dest = root/'source', root/'filtered'
            (source/'textures').mkdir(parents=True)
            for row in rows:
                (source/row['path']).write_bytes(body)
            manifest = source/'texture-localization.json'
            manifest.write_text(json.dumps(dict(format='at1-texture-localization-v1', locale='ru',
                                                elf_sha256=elf_sha, textures=rows, counts={})))
            self.assertEqual(labels.remaining_locale(source, dest, elf_sha), 2)
            filtered = json.loads((dest/manifest.name).read_text())
            self.assertEqual(filtered['textures'], rows[-1:])
            self.assertEqual(filtered['counts']['physical_dds_variants'], 1)
            self.assertEqual((dest/rows[-1]['path']).read_bytes(), body)
            self.assertTrue(all((source/row['path']).is_file() for row in rows))
            (source/rows[-1]['path']).write_bytes(body[::-1])
            invalid = root/'invalid'
            with self.assertRaisesRegex(ValueError, 'localized artwork payload mismatch'):
                labels.remaining_locale(source, invalid, elf_sha)
            self.assertFalse(invalid.exists())

    def test_existing_identity_and_native_style_domains(self):
        p, _ = labels.profile()
        self.assertEqual(len(p['labels']), 53)
        self.assertEqual(len({row['sprite'] for row in p['labels']}), len(p['labels']))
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
        recipes=ROOT/'localization/ru-opening/menu-labels.json'
        rpk=os.environ.get('AT1_LABEL_RPK')
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        if not rpk or not elf.is_file():
            self.skipTest('exact read-only ELF/RPK required')
        inputs={Path(path):hashlib.sha256(Path(path).read_bytes()).hexdigest()
                for path in (recipes,rpk,elf)}
        with tempfile.TemporaryDirectory() as directory:
            output=Path(directory)/'labels.at1labels'
            report=labels.compile_labels(recipes,None,elf,rpk,output,font=labels.FONT_FILE)
            self.assertEqual(report['count'],53)
            self.assertTrue(all(row['fit'] for row in report['labels']))
            self.assertTrue(output.is_file())
        self.assertEqual(inputs,{path:hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs})

if __name__ == '__main__': unittest.main()
