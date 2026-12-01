"""Pure preparation checks plus optional authenticated native source admission with retail inputs.

No game/GPU acceptance is implied. User-owned assets are never committed.
Run: python -m unittest discover -s tests -p test_native_battle_captions.py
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

class BattleCaptions(unittest.TestCase):
    def build(self, name, binary, runtime=False):
        command=shlex.split(os.environ.get('CXX','c++'))+['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
            '-I'+str(ROOT/'native')]
        if runtime: command+=['-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/engine/include')]
        if os.environ.get('AT1_SANITIZE')=='1':
            command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all']
        command+=[str(ROOT/'tests'/name),'-o',str(binary)]
        result=subprocess.run(command,capture_output=True,text=True,timeout=120)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)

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

    def test_source_admission_synthetic_font(self):
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        if not elf.is_file(): self.skipTest('AT1_ELF required for authenticated native caption source')
        self.assertEqual(hashlib.sha256(elf.read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
        sys.path.insert(0,str(ROOT/'tools'))
        sys.path.insert(0,str(ROOT/'tests/ui'))
        import instrument_texture_label_units as labels
        from test_native_caption_source import synthetic_catalog
        with tempfile.TemporaryDirectory() as tmp:
            catalog=Path(tmp)/'synthetic-font.at1labels'
            profile,digest=labels.profile();synthetic_catalog(catalog,profile,digest)
            binary=Path(tmp)/'battle-source';self.build('native_battle_caption_consumer.cpp',binary,True)
            # Geometry, admission and paint use actual retail source records;
            # these controlled masks do not establish production font pixels.
            self.source_modes(binary,elf,catalog)

    def test_production_draw(self):
        elf=os.environ.get('AT1_ELF');catalog=os.environ.get('AT1_LABEL_CATALOG')
        if not elf or not catalog: self.skipTest('AT1_ELF + AT1_LABEL_CATALOG required for retail consumer fixture')
        self.assertEqual(hashlib.sha256(Path(elf).read_bytes()).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
        self.assertEqual(hashlib.sha256(Path(catalog).read_bytes()).hexdigest(),'9343fcac3b6c71203aaac2f9ac0d45a1f823097d3e6440c0fbd0ce99c5e47976')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-consumer';self.build('native_battle_caption_consumer.cpp',binary,True)
            self.source_modes(binary,elf,catalog)

    def test_authenticated_materials(self):
        elf=os.environ.get('AT1_ELF'); catalog=os.environ.get('AT1_LABEL_CATALOG')
        if not elf or not catalog:
            self.skipTest('AT1_ELF + AT1_LABEL_CATALOG required for real battle materials')
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-materials'
            self.build('native_battle_caption_consumer.cpp',binary,True)
            env=dict(os.environ)
            for family in ('NAMES','COMMANDS','HEADINGS','STATS'):
                env[f'PS2_AT1_NATIVE_BATTLE_{family}']='1'
            blank=subprocess.check_output([str(binary),elf,catalog,'material-jpn'],env=env,text=True)
            self.assertEqual(blank.strip(),'0')
            table=ROOT/'localization/ru-opening/battle.at1text'
            env['PS2_AT1_BATTLE_TEXT']=str(table)
            env.pop('PS2_AT1_TEXTURE_LOCALE_ROOT',None)
            heading=subprocess.check_output([str(binary),elf,catalog,'source-heading'],env=env,text=True)
            self.assertIn('PASS native battle heading source without loose resources',heading)
            retail_rpk=os.environ.get('AT1_BATTLE_RPK')
            if retail_rpk:
                sys.path.insert(0,str(ROOT/'tools'))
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

    def test_installed_editable_table(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'battle-text'
            self.build('native_battle_text_cpu.cpp',binary)
            subprocess.run([str(binary),str(ROOT/'localization/ru-opening/battle.at1text')],
                           check=True,timeout=30)

if __name__=='__main__':unittest.main()
