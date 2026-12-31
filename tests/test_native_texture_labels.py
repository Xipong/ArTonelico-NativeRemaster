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
from unittest.mock import patch
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_native_labels as labels
from artonelico_resources import file_digest


class NativeLabelTests(unittest.TestCase):
    def test_texture_delivery_distinguishes_native_and_unused_source_variants(self):
        elf_sha = labels.profile()[0]['elf_sha256']
        body = b'DDS ' + bytes(124)
        menu = {'member_name': 'res/TIM/status/MENU_MOJI.tm2.lzr'}
        result2 = dict(root_name='fpack/battle.fp', root_ordinal=2355, member_ordinal=7,
                       member_name='res/TIM/battle/A7_RESULT2.tm2.lzr',
                       extent_sha256='c6621a4787311f0178ebbfb0c458d9e45fe3686f79793e7c54cf450183f9edc3')
        result3 = dict(result2, member_ordinal=8, member_name='res/TIM/battle/A7_RESULT3.tm2.lzr',
                       extent_sha256='f5a8de8c117a4e9f722b62032950d7c332b543e8e07ba9c341a1962a8299062c')
        speakers = tuple({'member_name': f'res/TIM/chara_name/AT_NAME{i:02}.tim.lzr'} for i in range(1,10))
        rows = []
        for index, identity in enumerate((menu, menu, *speakers, result2, result2, result3, result3, result3,
                                          dict(result2, extent_sha256='0'*64),
                                          dict(result3, member_ordinal=9),
                                          {'member_name': 'res/TIM/title/AT_LOGO1_1.tim.lzr'})):
            key = f'{index:x}-0-00000013'
            rows.append(dict(key=key, path=f'textures/{key}.dds', size=len(body),
                             sha256=hashlib.sha256(body).hexdigest(),
                             source=identity, text_regions=[{}]))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, dest = root/'source', root/'filtered'
            (source/'textures').mkdir(parents=True)
            for row in rows:
                (source/row['path']).write_bytes(body)
            manifest = source/'texture-localization.json'
            document = dict(format='at1-texture-localization-v1', locale='ru',
                            elf_sha256=elf_sha, textures=rows, counts={})
            manifest.write_text(json.dumps(document))
            self.assertEqual(labels.remaining_locale(source, dest, elf_sha),
                             dict(removed_dds=16, converted_dds=11, unused_dds=5, remaining_dds=3))
            filtered = json.loads((dest/manifest.name).read_text())
            self.assertEqual(filtered['textures'], rows[-3:])
            self.assertEqual(filtered['counts']['physical_dds_variants'], 3)
            for row in rows[-3:]:
                self.assertEqual((dest/row['path']).read_bytes(), body)
            self.assertTrue(all((source/row['path']).is_file() for row in rows))
            foreign_sha = 'f' * 64
            manifest.write_text(json.dumps(dict(document, elf_sha256=foreign_sha)))
            foreign = root/'foreign'
            self.assertEqual(labels.remaining_locale(source, foreign, foreign_sha),
                             dict(removed_dds=11, converted_dds=11, unused_dds=0, remaining_dds=8))
            self.assertEqual(json.loads((foreign/manifest.name).read_text())['textures'], rows[11:])
            manifest.write_text(json.dumps(document))
            # Mutate the copied bytes at publication instead of the original
            # input; validating the old file alone would falsely admit this.
            copyfile = labels.shutil.copyfile
            def changed_copy(old, new):
                copyfile(old, new)
                new.write_bytes(body[::-1])
            with patch.object(labels.shutil, 'copyfile', side_effect=changed_copy):
                with self.assertRaisesRegex(ValueError, 'localized artwork payload mismatch'):
                    labels.remaining_locale(source, root/'changed-copy', elf_sha)
            self.assertFalse((root/'changed-copy').exists())
            (source/rows[-1]['path']).write_bytes(body[::-1])
            invalid = root/'invalid'
            with self.assertRaisesRegex(ValueError, 'localized artwork payload mismatch'):
                labels.remaining_locale(source, invalid, elf_sha)
            self.assertFalse(invalid.exists())

    def test_partially_native_battle_result_sheets_keep_localized_art(self):
        # The result screen has native party/recovery captions, but the
        # title/money/detail art still consumes the original sheets.
        elf_sha = labels.profile()[0]['elf_sha256']
        body = b'DDS ' + bytes(124)
        names = ('RESULT_MOJI1', 'RESULT_PARTS1', 'RESULT_MOJI1')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, dest = root/'source', root/'filtered'
            (source/'textures').mkdir(parents=True)
            rows = []
            for index, name in enumerate(names):
                key = f'{index:x}-0-00000013'
                row = dict(key=key, path=f'textures/{key}.dds', size=len(body),
                           sha256=hashlib.sha256(body).hexdigest(),
                           source={'member_name': f'res/TIM/battle/{name}.tm2.lzr'},
                           text_regions=[{}])
                rows.append(row)
                (source/row['path']).write_bytes(body)
            manifest = 'texture-localization.json'
            (source/manifest).write_text(json.dumps(dict(
                format='at1-texture-localization-v1', locale='ru',
                elf_sha256=elf_sha, textures=rows)))
            self.assertEqual(labels.remaining_locale(source, dest, elf_sha)['remaining_dds'], 3)
            self.assertEqual(json.loads((dest/manifest).read_text())['textures'], rows)
            self.assertTrue(all((dest/row['path']).read_bytes() == body for row in rows))

    def test_existing_identity_and_native_style_domains(self):
        p, _ = labels.profile()
        self.assertEqual(len(p['labels']), 81)
        self.assertEqual([row['ja'] for row in p['labels'] if row['asset_id'] == 'r2553-m7'],
                         ['グラスメルクレシピカード', '人物カード', 'モンスターカード'])
        for row in p['labels']:
            if row['asset_id'] == 'r2553-m7' or row['sprite'] == '00411bc4':
                self.assertTrue(row['resident_ink'])
                self.assertEqual(int(row['table'], 16) + 20 * row['index'], int(row['sprite'], 16))
        self.assertEqual(len({row['sprite'] for row in p['labels']}), len(p['labels']))
        source = next(s for s in p['labels'] if s['ja'] == 'ヘルプ')
        r = dict(ja=source['ja'], rect=source['rect'], ru='Помощь', render='Справка',
                 native_preset=labels.PRESET, align='center', padding=1)
        text, values, layout = labels.caption_fields(r, source, {})
        self.assertEqual((text, values, layout), ('Справка', (24, 24, 1, 1, *source['size']), 0))
        for key, value in [('fill_rgba',[1,2,3,128]), ('stroke_width',0.5), ('align','justify'), ('ru','Справка\t')]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                changed = dict(r); changed.pop('render', None); changed[key] = value
                labels.caption_fields(changed, source, {})

    def test_real_catalog_compiler_keeps_source_inputs(self):
        recipes=ROOT/'localization/ru-opening/menu-labels.json'
        rpk=os.environ.get('AT1_LABEL_RPK')
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        if not rpk or not elf.is_file():
            self.skipTest('exact read-only ELF/RPK required')
        inputs={Path(path):file_digest(Path(path))
                for path in (recipes,rpk,elf)}
        with tempfile.TemporaryDirectory() as directory:
            output=Path(directory)/'labels.at1labels'
            report=labels.compile_labels(recipes,None,elf,rpk,output,font=labels.FONT_FILE)
            self.assertEqual(report['count'],len(labels.profile()[0]['labels']))
            self.assertTrue(all(row['fit'] for row in report['labels']))
            self.assertTrue(output.is_file())
        self.assertEqual(inputs,{path:file_digest(Path(path)) for path in inputs})

if __name__ == '__main__': unittest.main()
