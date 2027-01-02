"""Pure preparation checks plus optional authenticated native source admission with retail inputs.

No game/GPU acceptance is implied. User-owned assets are never committed.
Run: python tests/ui/test_native_battle_captions.py
"""
import hashlib
import os
from pathlib import Path
from struct import unpack_from
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / folder) for folder in ('tests', 'tests/ui', 'tools')]
from native_fixture_build import NativeProgram, WARNINGS, run_native
from caption_catalog import minimal_catalog
import build_native_labels as instrument

TABLE = ROOT / 'localization/ru-opening/battle.at1text'


class BattleCaptions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.work = Path(tmp.name)
        cls.elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
        cls.consumer = None

    @classmethod
    def build(cls, name, *includes):
        flags = ('-O1', '-g', *WARNINGS)
        if os.environ.get('AT1_SANITIZE') == '1':
            flags += ('-fsanitize=address,undefined', '-fno-sanitize-recover=all')
        return NativeProgram((f'tests/native_battle_{name}.cpp',), ('native', *includes), flags).build(cls.work / name)

    @classmethod
    def prepare_consumer(cls):
        if cls.consumer is None:
            cls.binding = instrument.profile()
            header = instrument.binding_header(cls.elf.read_bytes(), *cls.binding)
            (cls.work / 'battle_caption_binding.hpp').write_text(header)
            cls.consumer = cls.build('caption_consumer', cls.work, 'upstream/runtime/runtime/include')

    def retail_catalog(self):
        catalog = os.environ.get('AT1_LABEL_CATALOG')
        if not (os.environ.get('AT1_ELF') and catalog):
            self.skipTest('AT1_ELF + AT1_LABEL_CATALOG required for retail consumer fixture')
        self.prepare_consumer()
        return catalog

    def test_preparation(self):
        for name in ('names_tests', 'commands_tests', 'materials_cpu'):
            with self.subTest(name=name):
                run_native(self.build(name), timeout=60)

    def test_installed_editable_table(self):
        run_native(self.build('text_cpu'), TABLE)

    def source_modes(self, catalog):
        for mode in ('disabled', 'commands', 'names', 'enabled'):
            with self.subTest(mode=mode):
                flags = {f'PS2_AT1_NATIVE_BATTLE_{family.upper()}': str(int(mode in (family, 'enabled')))
                         for family in ('commands', 'names')}
                run_native(self.consumer, self.elf, catalog, mode, environment=flags, timeout=90,
                           expect=('PASS native battle caption source:',))

    def test_source_admission_minimal_catalog(self):
        if not self.elf.is_file():
            self.skipTest('AT1_ELF required for authenticated native caption source')
        self.prepare_consumer()
        catalog = self.work / 'minimal-outline.at1labels'
        minimal_catalog(catalog, *self.binding)
        self.source_modes(catalog)

    def test_production_draw(self):
        self.source_modes(self.retail_catalog())

    def asset(self, path, offset, size, digest, limit):
        from artonelico_resources import decompress_lzr
        with Path(path).open('rb') as stream:
            stream.seek(offset)
            extent = stream.read(size)
        self.assertEqual(hashlib.sha256(extent).hexdigest(), digest)
        return decompress_lzr(extent, maximum_size=limit)

    def test_authenticated_materials(self):
        catalog = self.retail_catalog()
        command = (self.consumer, self.elf, catalog)
        flags = {f'PS2_AT1_NATIVE_BATTLE_{name}': '0' for name in ('NAMES', 'COMMANDS', 'HEADINGS', 'STATS')}
        blank = run_native(*command, 'material-jpn', environment=flags).stdout
        self.assertEqual(blank.strip(), '0')
        enabled = dict.fromkeys(flags, '1')

        def render(table, mode='material-ru'):
            return run_native(*command, mode, environment={**enabled, 'PS2_AT1_BATTLE_TEXT': str(table)},
                              drop_prefixes=('PS2_AT1_TEXTURE_LOCALE_ROOT',)).stdout

        # Linux/direct component startup supplies the table and catalog, not
        # Windows launcher-only family flags. Exercise production defaults.
        source = run_native(*command, 'source-heading',
                            environment={'PS2_AT1_BATTLE_TEXT': str(TABLE), 'PS2_AT1_TEXT_GEOMETRY_TRACE': '1'},
                            drop_prefixes=('PS2_AT1_NATIVE_BATTLE_', 'PS2_AT1_TEXTURE_LOCALE_ROOT'),
                            expect=('PASS native battle heading source without loose resources',))
        self.assertIn('source=battle-heading result=prepared', source.stderr)
        self.assertIn('source=battle-heading result=owner-refused', source.stderr)
        retail_rpk = os.environ.get('AT1_BATTLE_RPK')
        if retail_rpk:
            atlas = self.work / 'original-at-battle.tim2'
            atlas.write_bytes(self.asset(retail_rpk, 1256851456, 10267,
                '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e', 2 * 1024 * 1024))
            enabled['AT1_TEST_STOCK_BATTLE_TIM2'] = str(atlas)
        default = render(TABLE).splitlines()
        self.assertEqual(len(default), 21)
        self.assertTrue(all(row.isdecimal() for row in default[:19]))
        self.assertEqual(default[19:], ['original', 'original'])

        def edit(edits, mode='material-ru'):
            lines = TABLE.read_text(encoding='utf-8').splitlines()
            changes = dict(edits)
            for i, line in enumerate(lines):
                key = line.split('\t', 1)[0]
                if key in changes:
                    lines[i] = f'{key}\t{changes.pop(key)}'
            self.assertFalse(changes, 'expected labels missing from the installed table')
            edited = self.work / 'edited.at1text'
            edited.write_text('\n'.join(lines) + '\n', encoding='utf-8')
            result = render(edited, mode).splitlines()
            self.assertEqual(len(result), 21)
            return result

        if retail_rpk:
            self.assertIn('stat.hp\tHP', TABLE.read_text(encoding='utf-8').splitlines())
            changed = edit({'stat.hp': 'PH'}, 'material-original-edit')
            self.assertEqual(changed[:19], default[:19])
            self.assertTrue(changed[19].isdecimal())
            self.assertEqual(changed[20], 'original')
        modified = edit({'battle.command.attack': 'Удар', 'battle.name.lyner': 'Лайнёр',
                         'battle.name.shurelia': 'Шурэль', 'stat.hp': 'ОЗ', 'stat.mp': 'ОМ'})
        self.assertTrue(all(row.isdecimal() for row in modified))
        self.assertEqual([i for i, row in enumerate(modified) if row != default[i]], [0, 10, 17, 19, 20])
        headings = edit({'heading.reyvateil': 'Певица', 'heading.commands': 'Приказы'})
        self.assertEqual([i for i, row in enumerate(headings) if row != default[i]], [18])

    def test_status_annotation_source_pixels(self):
        rpk = os.environ.get('AT1_BATTLE_RPK')
        if not rpk:
            self.skipTest('AT1_BATTLE_RPK required for AT_RING')
        catalog = self.retail_catalog()
        tim = self.asset(rpk, 1256869888, 7799,
                         '25d55341b5f09428297c07562409ef1ce222945bf25401de9284c3702dabacae', 65536)
        self.assertEqual(unpack_from('<II', tim), (0x10, 8))
        palette_bytes = unpack_from('<I', tim, 8)[0]
        self.assertEqual(unpack_from('<HH', tim, 16), (16, 7))
        palette = tim[20:8 + palette_bytes]
        self.assertEqual(unpack_from('<HH', tim, 8 + palette_bytes + 8), (64, 256))
        pixels = tim[8 + palette_bytes + 12:]
        self.assertEqual(len(pixels), 256 * 256 // 2)
        self.assertEqual(hashlib.sha256(pixels).hexdigest(),
                         '638a89611414183f1fec97e4ab8cfa62013644135ce4b595e72c59b8c86ad0c9')
        # The exact retail source descriptors own the seven index-plane cells
        # and both lists reference the same table with dynamic indices.
        elf = self.elf.read_bytes()
        read = instrument.elf_reader(elf, self.binding[0])
        for i, bank in enumerate((2, 3, 4, 2, 3, 4, 5)):
            self.assertEqual(unpack_from('<10H', read(0x4a1d10 + i * 20, 20)),
                             (789, 16*i, 239, 16*i+15, 254, 16, 16, bank, 0, 0))
            for row in (0x4a7608, 0x4a77b8):
                self.assertEqual(unpack_from('<I', read(row + 48*i, 4))[0], 0x4a1d10)
        image = self.work / 'ring-indexed.bin'
        image.write_bytes(pixels)
        colors = self.work / 'ring-colors.bin'
        colors.write_bytes(palette)
        invalid = self.work / 'invalid-battle.at1text'
        invalid.write_text('invalid\n', encoding='utf-8')
        for mode, table in (('ring-jp', None), ('ring-disabled', invalid), ('ring-ru', TABLE)):
            with self.subTest(mode=mode):
                env = {'AT1_TEST_RING_INDEXED_IMAGE': str(image), 'AT1_TEST_RING_PALETTE': str(colors)}
                if table is not None:
                    env['PS2_AT1_BATTLE_TEXT'] = str(table)
                run_native(self.consumer, self.elf, catalog, mode, environment=env,
                           drop_prefixes=('PS2_AT1_NATIVE_BATTLE_', 'PS2_AT1_BATTLE_TEXT'),
                           expect=(f'PASS {mode}:',))

    def test_resistance_effect_source_pixels(self):
        installed = os.environ.get('AT1_INSTALLED_TEST_DATA') or os.environ.get('AT1_INSTALLED_GAME_DATA')
        fp = Path(installed) / 'assets/rpk/fpack/battle.fp' if installed else None
        rpk = os.environ.get('AT1_BATTLE_RPK')
        use_pack = fp is not None and fp.is_file()
        if not self.elf.is_file() or not (use_pack or rpk):
            self.skipTest('AT1_ELF and installed battle.fp or AT1_BATTLE_RPK required')
        self.prepare_consumer()
        catalog = self.work / 'effect.at1labels'
        minimal_catalog(catalog, *self.binding)
        tim = self.asset(fp if use_pack else rpk, 125 * 2048 if use_pack else 1257005056, 12214,
                         '50401721a6f4860cdb09b25123d8576edaf71b20f4ed8619f9647b9d9d4495e9', 65536)
        self.assertEqual(unpack_from('<III4xHH', tim), (0x10, 8, 524, 16, 16))
        self.assertEqual(unpack_from('<I4xHH', tim, 532), (32780, 64, 256))
        image = self.work / 'con-moji3.tim'
        image.write_bytes(tim)
        painted = self.work / 'resistance-indices.bin'
        invalid = self.work / 'invalid-effect.at1text'
        invalid.write_text('invalid\n', encoding='utf-8')
        for mode, table in (('resist-jp', None), ('resist-disabled', invalid), ('resist-ru', TABLE)):
            with self.subTest(mode=mode):
                env = {'AT1_TEST_EFFECT_IMAGE': str(image)}
                if mode == 'resist-ru':
                    env['AT1_TEST_EFFECT_OUTPUT'] = str(painted)
                if table is not None:
                    env['PS2_AT1_BATTLE_TEXT'] = str(table)
                run_native(self.consumer, self.elf, catalog, mode, environment=env,
                           drop_prefixes=('PS2_AT1_NATIVE_BATTLE_', 'PS2_AT1_BATTLE_TEXT'),
                           expect=(f'PASS {mode}:',))
                if mode == 'resist-ru':
                    # Reviewed Days One masks: «Защита от огня / молний / льда / ветра».
                    self.assertEqual(hashlib.sha256(painted.read_bytes()).hexdigest(),
                                     'ddf18fe3acabd075c1a998f6dad78436caab335f0f0969267927863c92c4f151')

    def test_turn_queue_source_pixels(self):
        rpk = os.environ.get('AT1_BATTLE_RPK')
        if not rpk:
            self.skipTest('AT1_BATTLE_RPK required for TURNICON2')
        catalog = self.retail_catalog()
        tim = self.asset(rpk, 1257312256, 3982,
                         '4ef37e997338ac849b2791efe7d0f8631725f1e6a96529d517b23aa3daff7d0b', 32768)
        self.assertEqual(unpack_from('<II', tim), (0x10, 9))
        palette_bytes = unpack_from('<I', tim, 8)[0]
        self.assertEqual(unpack_from('<HH', tim, 16), (256, 1))
        palette = unpack_from('<256H', tim, 20)
        self.assertEqual([palette[index] for index in (0, 15, 20, 47, 54)],
                         [0, 0xAD6B, 0xB9CE, 0xDEF7, 0xFFFF])
        self.assertEqual([palette[index] for index in (1, 55, 59, 65, 70)],
                         [0, 0x8802, 0xAC0B, 0xDC17, 0xFC1F])
        self.assertEqual(unpack_from('<HH', tim, 8 + palette_bytes + 8), (64, 128))
        pixels = tim[8 + palette_bytes + 12:]
        self.assertEqual(len(pixels), 128 * 128)
        image = self.work / 'turn-indexed.bin'
        image.write_bytes(pixels)
        for locale in ('JP', 'RU'):
            with self.subTest(locale=locale):
                run_native(self.consumer, self.elf, catalog, 'turn-' + locale.lower(),
                           environment={'AT1_TEST_TURN_INDEXED_IMAGE': str(image)},
                           expect=(f'PASS {locale} turn queue',))


if __name__ == '__main__':
    unittest.main()
