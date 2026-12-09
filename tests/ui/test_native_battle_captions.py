"""Pure preparation checks plus optional authenticated native source admission with retail inputs.

No game/GPU acceptance is implied. User-owned assets are never committed.
Run: python tests/ui/test_native_battle_captions.py
"""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_texture_label_units as instrument


class BattleCaptions(unittest.TestCase):
    def build(self, name, binary, includes=()):
        command=shlex.split(os.environ.get('CXX','c++'))+['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
            '-I'+str(ROOT/'native')]
        command.extend('-I'+str(directory) for directory in includes)
        if os.environ.get('AT1_SANITIZE')=='1':
            command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all']
        command+=[str(ROOT/'tests'/name),'-o',str(binary)]
        result=subprocess.run(command,capture_output=True,text=True,timeout=120)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)

    def build_consumer(self, binary, elf):
        profile,digest=instrument.profile()
        (binary.parent/'battle_caption_binding.hpp').write_text(instrument.prefix(Path(elf).read_bytes(),profile,digest))
        self.build('native_battle_caption_consumer.cpp',binary,
                   (binary.parent,ROOT/'upstream/runtime/runtime/include'))
        return profile,digest

    def test_preparation(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ('native_battle_names_tests.cpp','native_battle_commands_tests.cpp','native_battle_materials_cpu.cpp'):
                binary=Path(tmp)/name.removesuffix('.cpp')
                self.build(name,binary)
                subprocess.run([str(binary)],check=True,timeout=60)

    def source_modes(self, binary, elf, catalog):
        for mode in ('disabled','commands','names','enabled'):
            env=dict(os.environ)
            for flag in ('PS2_AT1_NATIVE_BATTLE_NAMES','PS2_AT1_NATIVE_BATTLE_COMMANDS'):
                env[flag]='1' if mode=='enabled' or mode==('commands' if flag.endswith('COMMANDS') else 'names') else '0'
            result=subprocess.run([str(binary),str(elf),str(catalog),mode],env=env,
                                  capture_output=True,text=True,timeout=90)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('PASS native battle caption source:',result.stdout)

    def test_source_admission_minimal_catalog(self):
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        if not elf.is_file(): self.skipTest('AT1_ELF required for authenticated native caption source')
        sys.path.insert(0,str(ROOT/'tests/ui'))
        from caption_catalog import minimal_catalog
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-source'
            profile,digest=self.build_consumer(binary,elf)
            catalog=Path(tmp)/'minimal-outline.at1labels'
            minimal_catalog(catalog,profile,digest)
            self.source_modes(binary,elf,catalog)

    def test_production_draw(self):
        elf=os.environ.get('AT1_ELF');catalog=os.environ.get('AT1_LABEL_CATALOG')
        if not elf or not catalog: self.skipTest('AT1_ELF + AT1_LABEL_CATALOG required for retail consumer fixture')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-consumer';self.build_consumer(binary,elf)
            self.source_modes(binary,elf,catalog)

    def test_authenticated_materials(self):
        elf=os.environ.get('AT1_ELF'); catalog=os.environ.get('AT1_LABEL_CATALOG')
        if not elf or not catalog:
            self.skipTest('AT1_ELF + AT1_LABEL_CATALOG required for real battle materials')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-materials'
            self.build_consumer(binary,elf)
            env=dict(os.environ)
            for family in ('NAMES','COMMANDS','HEADINGS','STATS'):
                env[f'PS2_AT1_NATIVE_BATTLE_{family}']='1'
            jpn=dict(env)
            for family in ('NAMES','COMMANDS','HEADINGS','STATS'):
                jpn[f'PS2_AT1_NATIVE_BATTLE_{family}']='0'
            blank=subprocess.check_output([str(binary),elf,catalog,'material-jpn'],env=jpn,text=True)
            self.assertEqual(blank.strip(),'0')
            table=ROOT/'localization/ru-opening/battle.at1text'
            env['PS2_AT1_BATTLE_TEXT']=str(table)
            env.pop('PS2_AT1_TEXTURE_LOCALE_ROOT',None)
            heading=subprocess.check_output([str(binary),elf,catalog,'source-heading'],env=env,text=True)
            self.assertIn('PASS native battle heading source without loose resources',heading)
            retail_rpk=os.environ.get('AT1_BATTLE_RPK')
            if retail_rpk:
                from artonelico_resources import decompress_lzr
                with Path(retail_rpk).open('rb') as f:
                    f.seek(1256851456)
                    extent=f.read(10267)
                self.assertEqual(hashlib.sha256(extent).hexdigest(),
                                 '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e')
                atlas=Path(tmp)/'original-at-battle.tim2'
                atlas.write_bytes(decompress_lzr(extent,maximum_size=2*1024*1024))
                env['AT1_TEST_STOCK_BATTLE_TIM2']=str(atlas)
            default=subprocess.check_output([str(binary),elf,catalog,'material-ru'],env=env,text=True).splitlines()
            self.assertEqual(len(default),21)
            self.assertTrue(all(row.isdecimal() for row in default[:19]),
                            'all translated battle captions must prepare with no texture locale')
            self.assertEqual(default[19:], ['original','original'])
            if retail_rpk:
                stock_edit = Path(tmp)/'original-glyph-edit.at1text'
                stock_edit.write_text(table.read_text(encoding='utf-8').replace('stat.hp\tHP', 'stat.hp\tPH'),
                                      encoding='utf-8')
                env['PS2_AT1_BATTLE_TEXT']=str(stock_edit)
                changed=subprocess.check_output([str(binary),elf,catalog,'material-original-edit'],env=env,text=True).splitlines()
                self.assertEqual(changed[:19], default[:19]); self.assertEqual(changed[20], 'original')
                self.assertTrue(changed[19].isdecimal(), 'an edited label can still use the original font cells')
            edited=Path(tmp)/'edited.at1text'
            edits={'battle.command.attack':'Удар','battle.name.lyner':'Лайнёр',
                   'battle.name.shurelia':'Шурэль','stat.hp':'ОЗ','stat.mp':'ОМ'}
            text=[f'{key}\t{edits[key]}' if key in edits else line
                  for line in table.read_text(encoding='utf-8').splitlines()
                  for key in (line.split('\t',1)[0],)]
            edited.write_text('\n'.join(text)+'\n',encoding='utf-8')
            env['PS2_AT1_BATTLE_TEXT']=str(edited)
            modified=subprocess.check_output([str(binary),elf,catalog,'material-ru'],env=env,text=True).splitlines()
            self.assertEqual(len(modified),21)
            self.assertEqual([i for i,pair in enumerate(zip(default, modified)) if pair[0]!=pair[1]],[0,10,17,19,20])

    def test_turn_queue_source_pixels(self):
        elf = os.environ.get('AT1_ELF')
        catalog = os.environ.get('AT1_LABEL_CATALOG')
        rpk = os.environ.get('AT1_BATTLE_RPK')
        if not (elf and catalog and rpk):
            self.skipTest('AT1_ELF + AT1_LABEL_CATALOG + AT1_BATTLE_RPK required for TURNICON2')
        from artonelico_resources import decompress_lzr
        from struct import unpack_from
        with Path(rpk).open('rb') as f:
            f.seek(1257312256)
            extent = f.read(3982)
        self.assertEqual(hashlib.sha256(extent).hexdigest(),
                         '4ef37e997338ac849b2791efe7d0f8631725f1e6a96529d517b23aa3daff7d0b')
        tim = decompress_lzr(extent, maximum_size=32768)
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
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'battle-turn'
            self.build_consumer(binary, elf)
            image = Path(tmp) / 'turn-indexed.bin'
            image.write_bytes(pixels)
            env = dict(os.environ, AT1_TEST_TURN_INDEXED_IMAGE=str(image))
            for locale in ('JP', 'RU'):
                result = subprocess.run([str(binary), elf, catalog, 'turn-' + locale.lower()],
                                        env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn(f'PASS {locale} turn queue', result.stdout)

    def test_installed_editable_table(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-text'
            self.build('native_battle_text_cpu.cpp',binary)
            subprocess.run([str(binary),str(ROOT/'localization/ru-opening/battle.at1text')],
                           check=True,timeout=30)

if __name__=='__main__':unittest.main()
