"""Production recipe -> dense glyph catalog -> native caption values -> pixels.

Retail AOT execution is verified separately by test_native_caption_source.
The parent frame here is an explicit source-owner fixture.
"""
from __future__ import annotations

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import struct
import subprocess
import tempfile
import unittest
from unittest import mock
import zlib
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import build_native_labels as labels
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_circular_caption_coverage = NativeProgram(
    ('tests/ui/native_caption_mask_cpu.cpp',),
    includes=('native',),
    flags=('-O1', *WARNINGS, *SANITIZERS),
).test()


def caption_consumer(elf,out):
    p,digest=labels.profile()
    (out/'caption_source_binding.hpp').write_text(labels.binding_header(elf.read_bytes(),p,digest))
    binary=out/'caption-test'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer',
        *(['-Wl,--stack,16777216'] if sys.platform=='win32' else ['-no-pie']),
        '-I'+str(out),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),
        str(ROOT/'tests/ui/native_caption_font_test.cpp'),str(ROOT/'native/at1_texture_labels.cpp'),'-o',str(binary)]
    subprocess.run(command,check=True,timeout=90)
    return binary,command


def test_caption_native_consumer_with_minimal_catalog(tmp_path):
    import pytest
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not elf.is_file():pytest.skip('requires authenticated source ELF; pinned outlines are bundled')
    sys.path.insert(0,str(Path(__file__).parent))
    from caption_catalog import minimal_catalog
    p,digest=labels.profile();catalog=tmp_path/'minimal.at1labels'
    minimal_catalog(catalog,p,digest)
    raw=bytearray(catalog.read_bytes()[:-4])
    count,=struct.unpack_from('<I',raw,72)
    struct.pack_into('<I',raw,72,count+1)
    text='Справка'.encode();sprite=int(next(row['sprite'] for row in p['labels'] if row['ja']=='ヘルプ'),16)
    raw+=struct.pack('<III6iI',1,1,sprite,24,24,0,0,154,32,len(text))+text
    raw+=struct.pack('<I',zlib.crc32(raw));catalog.write_bytes(raw)
    binary,_=caption_consumer(elf,tmp_path)
    env=os.environ|{'PS2_AT1_NATIVE_LABELS':str(catalog),'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'}
    for mode in ('enabled','all','ordinary','map'):
        subprocess.run([str(binary),str(elf),mode],env=env,check=True,timeout=30)
    subprocess.run([str(binary),str(elf),'map-disabled'],env=env|{'PS2_AT1_NATIVE_LABELS':''},check=True,timeout=30)
    broken=tmp_path/'trailing.at1labels';broken.write_bytes(raw+b'!')
    subprocess.run([str(binary),str(elf),'disabled'],env=env|{'PS2_AT1_NATIVE_LABELS':str(broken)},check=True,timeout=30)
    edited=tmp_path/'edited.at1labels'
    variant=bytearray(raw[:-(8+len(text))])
    alternate='Помощь'.encode()
    variant+=struct.pack('<I',len(alternate))+alternate
    variant+=struct.pack('<I',zlib.crc32(variant));edited.write_bytes(variant)
    for selected,expected in ((None,'absent'),(broken,'invalid'),
                              (catalog,hashlib.sha256(raw).hexdigest()),
                              (edited,hashlib.sha256(variant).hexdigest())):
        subprocess.run([str(binary),str(elf),'checkpoint-labels',expected],
                       env=env|{'PS2_AT1_NATIVE_LABELS':str(selected) if selected else ''},
                       check=True,timeout=30)


def test_authored_sibling_and_mask_reach_the_native_draw(tmp_path):
    import pytest
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not elf.is_file():pytest.skip('requires authenticated source ELF')
    profile,digest=labels.profile()
    assets={a['id']:a for a in labels.load(ROOT/'localization/ru-opening/menu-labels.json')['assets']}
    rows=[]
    for src in profile['labels']:
        asset=assets[src['asset_id']]
        region=next(r for r in asset['text_regions'] if (r['ja'],r['rect'])==(src['ja'],src['rect']))
        text,fields,layout=labels.caption_fields(region,src,asset)
        raw=text.encode()
        rows.append(labels.CAPTION_ROW.pack(1,layout,int(src['sprite'],16),*fields,len(raw))+raw)
    font=labels.FONT_FILE.read_bytes()
    body=labels.HEADER.pack(labels.MAGIC,bytes.fromhex(profile['elf_sha256']),bytes.fromhex(digest),
                            len(rows),len(font))+font+b''.join(rows)
    catalog=tmp_path/'authored.at1labels'
    catalog.write_bytes(body+struct.pack('<I',zlib.crc32(body)))
    binary,_=caption_consumer(elf,tmp_path)
    env=os.environ|{'PS2_AT1_NATIVE_LABELS':str(catalog),'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'}
    # Native packet fixtures use authenticated stock widgets and texture
    # descriptors. Only catalog assembly is synthetic (no private RPK).
    for mode in ('status','extra','config-save','secondary'):
        subprocess.run([binary,elf,mode],env=env,check=True,timeout=30)


class CaptionFontTests(unittest.TestCase):
    def test_menu_only_sizes_keep_shared_pc_and_battle_font(self):
        # Exercise the real recipe compiler with the retail source/font
        # boundaries substituted. The PC and battle sizes must survive even
        # when the only menu row uses em22.
        binding,digest=labels.profile()
        source=next(row for row in binding['labels'] if row['ja']=='ヘルプ')
        binding=dict(binding,assets=[],labels=[source])
        region=dict(ja=source['ja'],rect=source['rect'],ru='Тест',
                    native_preset=labels.PRESET,font_size=22,minimum_font_size=22)
        recipe=dict(format='at1-texture-authoring-recipes-v1',assets=[dict(
            id=source['asset_id'],style='menu',text_regions=[region])])
        selected=[]
        def provider(path,sizes):
            selected.append(set(sizes))
            glyphs={c:dict(width=8,height=16,y=-16) for c in region['ru']}
            return b'font-fixture',{em:glyphs for em in sizes},dict(faces=sorted(sizes))
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            recipes=root/'recipe.json';recipes.write_text(json.dumps(recipe,ensure_ascii=False),encoding='utf-8')
            elf=root/'fixture.elf';elf.write_bytes(b'fixture')
            with mock.patch.object(labels,'profile',return_value=(binding,digest)), \
                 mock.patch.object(labels,'elf_reader',return_value=lambda *_:b''), \
                 mock.patch('extract_texture_localization.inventory',return_value=[]), \
                 mock.patch.object(labels,'font_asset',side_effect=provider):
                result=labels.compile_labels(recipes,root,elf,root/'fixture.rpk',root/'labels.at1labels',font=root/'fixture.otf')
        self.assertEqual(selected,[{11,12,13,14,16,19,22,24}])
        self.assertEqual(result['labels'][0]['fit']['em'],22)

    def test_menu_preset_owns_caption_style(self):
        source=next(row for row in labels.profile()[0]['labels'] if row['ja']=='ヘルプ')
        r=dict(ja=source['ja'],rect=source['rect'],ru='Справка',native_preset=labels.PRESET)
        text,values,layout=labels.caption_fields(r,source,{})
        self.assertEqual((text,values,layout),('Справка',(24,24,0,0,*source['size']),0))
        page=next(row for row in labels.profile()[0]['labels'] if row['ja']=='Page' and 'sibling_anchor' in row)
        full=dict(ja='Page',rect=page['rect'],ru='Страница',native_preset=labels.PRESET,
                  native_layout='before-sibling',align='right',font_size=14,minimum_font_size=14)
        self.assertEqual(labels.caption_fields(full,page,{}),('Страница',(14,14,2,0,80,15),2))
        with self.assertRaises(ValueError): labels.caption_fields(full,source,{})
        with self.assertRaises(ValueError): labels.caption_fields(dict(full,align='left'),page,{})
        # Geometry belongs to the bound source, not a particular word, paint
        # style, sprite address, or a built-in Page width.
        other = dict(source, sibling_anchor=dict(owner='item_sheet_counter', width=102, gap=5))
        self.assertEqual(labels.caption_fields(full,other,{})[1][-2:],(102,source['size'][1]))
        for anchor in (dict(owner='unbound',width=80,gap=3),
                       dict(owner='item_sheet_counter',width=0,gap=3),
                       dict(owner='item_sheet_counter',width=80,gap=17)):
            with self.subTest(anchor=anchor), self.assertRaises(ValueError):
                labels.caption_fields(full,dict(page,sibling_anchor=anchor),{})

        r.pop('native_preset')
        with self.assertRaises(ValueError): labels.caption_fields(r,source,{})
        r['native_preset'] = labels.PRESET
        for patch in [dict(native_preset='unknown'),dict(native_layout='anywhere'),dict(fill_rgba=[1,2,3,128]),
                      dict(stroke_width=1),dict(letter_spacing=1),dict(minimum_font_size=25),dict(ru='\nСправка')]:
            with self.subTest(patch=patch), self.assertRaises(ValueError):
                labels.caption_fields(dict(r,**patch),source,{})

    def test_system_mode_preserves_logo_without_an_editable_crop(self):
        source=next(row for row in labels.profile()[0]['labels'] if row['sprite']=='00415a58')
        region=dict(ja=source['ja'],rect=source['rect'],ru='Стерео',native_preset=labels.PRESET)
        self.assertEqual(source['size'],[127,62])
        self.assertEqual(source['rect'],[0,36,127,26])
        self.assertEqual(labels.caption_fields(region,source,{})[1][-2:],(127,26))
        for edit in (dict(native_layout='shared-title-left'),dict(preserve_top=0)):
            with self.assertRaises(ValueError):
                labels.caption_fields(dict(region,**edit),source,{})

    def test_authored_tint_masks_do_not_change_outlined_captions(self):
        rows = {r['sprite']:r for r in labels.profile()[0]['labels']}
        self.assertEqual({addr for addr,r in rows.items() if r.get('paint') == 'tint-mask'},
                         {'00411e0c','00411e84','00411de4','00411df8','004137cc'})
        self.assertEqual(rows['004119e4']['paint'],'status-neutral')
        self.assertEqual(labels.CAPTION_ROLES['tint-mask'],labels.CAPTION_ROLES['status-neutral'])

    def test_shipped_heading_roles(self):
        profile,_=labels.profile()
        assets=labels.load(ROOT/'localization/ru-opening/menu-labels.json')['assets']
        headings,options={},{}
        for source in profile['labels']:
            is_heading=source['table']=='00411c18' and source['index'] in {0,1,2,4,6,7,8,9,10,11,12,19}
            if not is_heading and source.get('paint')!='system-option':
                continue
            asset=next(a for a in assets if a['id']==source['asset_id'])
            region=next(r for r in asset['text_regions'] if r['rect']==source['rect'])
            text,(em,minimum,_,_,width,height),shared=labels.caption_fields(region,source,asset)
            if is_heading:
                headings[source['index']]=(em,minimum,shared,width,height)
            else:
                options[source['ja']]=(em,minimum,shared,width)
                self.assertEqual(text,region['ru'])
        self.assertEqual(len(headings),12)
        self.assertEqual(set(headings.values()),{(20,20,1,154,32)})
        self.assertEqual(len(options),6)
        self.assertEqual(set(options.values()),{(14,14,0,74)})

    def test_actual_font_producer_runtime_and_visual(self):
        rpk=os.environ.get('AT1_LABEL_RPK')
        if not rpk:
            self.skipTest('matching retail RPK required')
        recipes=ROOT/'localization/ru-opening/menu-labels.json'
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        with tempfile.TemporaryDirectory() as directory:
            out=Path(directory)
            payload=out/'меню с пробелом.at1labels'
            report_path=out/'catalog-report.json'
            cmd=[sys.executable,str(ROOT/'tools/build_native_labels.py'),'--recipes',str(recipes),
                 '--elf',str(elf),'--rpk',rpk,'--output',str(payload),'--report',str(report_path)]
            run=subprocess.run(cmd,text=True,capture_output=True,timeout=60)
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)
            report=json.loads(report_path.read_text())
            self.assertEqual(report['count'],81)
            self.assertEqual([(r['sprite'],r['render'],r['admitted_extent']) for r in report['labels']
                              if r['ja']=='No.'],[('004137cc','№',[28,15])])
            # Bank 3 on the collection sheet is legal. The native load below
            # must not reject the entire catalog using CARD_MAGIC's bank count.
            read_sprite=labels.elf_reader(elf.read_bytes(),labels.profile()[0])
            self.assertEqual(read_sprite(0x4167b0,20)[14],3)
            self.assertEqual({row['sprite']: (row['render'], row['admitted_extent'])
                              for row in report['labels'] if row['asset_id']=='r2553-m7' or row['sprite']=='00411bc4'},
                             {'00411bc4': ('Вещь', [50, 18]), '00416788': ('Рецепт синтеза', [155, 15]),
                              '0041679c': ('Карта персонажа', [155, 15]), '004167b0': ('Карта монстра', [155, 15])})
            system={row['ja']:row['fit']['em'] for row in report['labels'] if row['paint']=='system-option'}
            self.assertEqual(system,dict.fromkeys(('文字表示','振動','音声','BGM','効果音','サウンド'),14))
            # The same source wording can have distinct boxes on different sheets.
            self.assertEqual({(row['asset_id'],row['ja']): (row['render'], row['admitted_extent'])
                              for row in report['labels'] if row['ja'] in {
                                  'Talk','Money','NEXT','EXP','Page','TOTAL','LV CHANGE','Stereo mode'}},
                             {('r2269-m6','Talk'): ('Беседы', [48, 18]), ('r2269-m6','Money'): ('Деньги', [71, 21]),
                              ('r2269-m16','NEXT'): ('До ур.', [47, 14]), ('r2553-m9','Page'): ('Страница', [80, 15]),
                              ('r2269-m11','Page'): ('Стр.', [45, 17]), ('r2269-m0','EXP'): ('Опыт', [35, 14]),
                              ('r2269-m0','NEXT'): ('До ур.', [48, 14]), ('r2269-m16','TOTAL'): ('Итого', [44, 13]),
                              ('r2553-m6','Page'): ('Стр.', [44, 15]), ('r2553-m6','TOTAL'): ('Итого', [44, 13]),
                              ('r2553-m6','LV CHANGE'): ('Смена ур.', [63, 15]),
                              ('r2406-m2','Stereo mode'): ('Режим стерео', [127, 26])})
            self.assertEqual(report['font']['sha256'],labels.FONT_SHA)
            raw = payload.read_bytes()
            font = labels.FONT_FILE.read_bytes()
            self.assertEqual(raw[:8], labels.MAGIC)
            self.assertEqual(struct.unpack_from('<I', raw, 76)[0], len(font))
            self.assertEqual(raw[labels.HEADER.size:labels.HEADER.size + len(font)], font)
            self.assertLess(len(raw), len(font) + 6000)
            self.assertTrue(all(row['fit'] for row in report['labels']))
            binary,_=caption_consumer(elf,out)
            captures=out/'captures'; captures.mkdir()
            env=dict(os.environ)
            env.pop('PS2_AT1_NATIVE_LABELS',None)
            env.pop('AT1_CAPTION_CAPTURE_DIR',None)

            def execute(mode,path=None,capture=False):
                selected=dict(env)
                if path:
                    selected['PS2_AT1_NATIVE_LABELS']=str(path)
                if capture:
                    selected['AT1_CAPTION_CAPTURE_DIR']=str(captures)
                r=subprocess.run([str(binary),str(elf),mode],env=selected,text=True,capture_output=True,timeout=30)
                self.assertEqual(r.returncode,0,r.stdout+r.stderr)
                return json.loads(r.stdout)

            execute('enabled',payload)
            execute('ordinary',payload)
            execute('secondary',payload)
            execute('status',payload,True)
            execute('status-disabled')
            # The chart labels share an indexed plane with live gauge art;
            # exercise the upload, not a reconstruction of its source colors.
            from extract_texture_localization import inventory, indexed_picture
            panel=next(r for r in inventory(elf,rpk) if r['root_ordinal']==2269 and r['member_ordinal']==4)
            with Path(rpk).open('rb') as f:
                f.seek(panel['offset'])
                _,plane,_=indexed_picture(labels.ar.decompress_lzr(f.read(panel['size']),8<<20))
            (captures/'status.raw').write_bytes(plane)
            execute('chart-disabled',capture=True)
            execute('chart',payload,True)
            updated=(captures/'chart.raw').read_bytes()
            self.assertEqual(len(updated),256*256)
            remaining=bytearray(updated)
            for x,y,w,h in ((157,95,65,20),(123,115,99,20),(123,152,102,21),(11,208,104,21)):
                offsets=[256*row+x for row in range(y,y+h)]
                ink=b''.join(updated[i:i+w] for i in offsets)
                self.assertGreater(ink.count(215),40)
                self.assertNotEqual(ink,b''.join(plane[i:i+w] for i in offsets))
                for i in offsets: remaining[i:i+w]=plane[i:i+w]
            self.assertEqual(remaining,plane,'changed graph, gauge, percent sign or number artwork')
            execute('map',payload)
            execute('map-disabled')
            execute('config-save',payload,True)
            execute('config-save-disabled')
            execute('extra',payload)
            execute('extra-disabled')
            # A valid older caption package still uses the original 44×15.
            short_recipe=json.loads(recipes.read_text())
            page=next(region for asset in short_recipe['assets'] for region in asset['text_regions']
                      if region.get('native_layout')=='before-sibling')
            page.pop('native_layout')
            page['ru']='Стр.'
            path=out/'short.json'
            path.write_text(json.dumps(short_recipe,ensure_ascii=False))
            short=out/'short.at1labels'
            labels.compile_labels(path,None,elf,rpk,short)
            execute('extra-short',short)
            # The package cannot widen arbitrary draws or invent a header width.
            invalid=bytearray(raw)
            pos=labels.HEADER.size+len(font)
            while pos < len(invalid)-4:
                preset,layout,sprite,em,minimum,align,padding,w,h,n=labels.CAPTION_ROW.unpack_from(invalid,pos)
                if layout==2:
                    self.assertEqual((sprite,w,h),(0x41386c,80,15))
                    struct.pack_into('<i',invalid,pos+28,81)
                    break
                pos+=labels.CAPTION_ROW.size+n
            else:
                self.fail('missing wide Page row')
            struct.pack_into('<I',invalid,len(invalid)-4,zlib.crc32(invalid[:-4]))
            invalid_path=out/'wrong-width.at1labels'
            invalid_path.write_bytes(invalid)
            execute('extra-disabled',invalid_path)
            result=execute('all',payload,True)
            outcomes={row['index']:bool(row['submitted']) for row in result['rows']}
            wide=[row for row in report['labels'] if row['native_layout']=='shared-title-left']
            self.assertEqual(outcomes,{row['index']:True for row in wide})
            # Read the rendered body, not the nominal em or descenders.
            # The first capital's vertical band stays on the same baseline
            # even when the rest of the heading contains descenders.
            from PIL import Image
            def leading_ink(name,width,height):
                image=Image.frombytes('RGBA',(width*4,height*4),(captures/f'{name}.rgba').read_bytes())
                x0,y0,x1,y1=image.getchannel('A').getbbox()
                self.assertGreater(min(x0,y0,image.width-x1,image.height-y1),0)
                pixels=image.load()
                band=[]
                for x in range(x0,x1):
                    column=[y for y in range(y0,y1) if pixels[x,y][3]>=120 and pixels[x,y][0]<120]
                    if band and not column:
                        break
                    band.extend(column)
                return min(band),max(band)
            caps=[leading_ink(index,154,32) for index in [*outcomes,20]]
            self.assertEqual(len(set(caps)),1)
            rows=[leading_ink(int(row['sprite'],16),*row['admitted_extent'])
                  for row in report['labels'] if row['paint']=='system-option']
            self.assertGreater(caps[0][1]-caps[0][0],max(b-a for a,b in rows))
            self.assertLessEqual(max(a for a,b in rows)-min(a for a,b in rows),3)
            execute('disabled')
            revised=labels.load(recipes)
            help_region=next(row for asset in revised['assets'] for row in asset['text_regions'] if row['ja']=='ヘルプ')
            help_region.update(ru='Ёж AV fi!?',font_size=16,minimum_font_size=16)
            edit_path=out/'edited.json'
            edit_path.write_text(json.dumps(revised,ensure_ascii=False),encoding='utf-8')
            edit_payload=out/'edited.at1labels'
            labels.compile_labels(edit_path,None,elf,rpk,edit_payload,font=labels.FONT_FILE)
            execute('edited',edit_payload)
            help_region.update(ru='Справка',font_size=24,minimum_font_size=24,native_layout='original')
            edit_path.write_text(json.dumps(revised,ensure_ascii=False),encoding='utf-8')
            with self.assertRaisesRegex(ValueError,'exceeds its caption box'):
                labels.compile_labels(edit_path,None,elf,rpk,out/'overflow.at1labels',font=labels.FONT_FILE)
            rows = labels.HEADER.size + len(font)
            for name,offset,value in (
                ('font-identity', labels.HEADER.size, 0), ('font-empty', 76, 0),
                ('font-overflow', 76, labels.MAX_PACKAGE_BYTES), ('preset', rows, 0),
                ('layout', rows + 4, 2), ('label-size', rows + 12, 33),
            ):
                variant=bytearray(raw)
                struct.pack_into('<I',variant,offset,value)
                struct.pack_into('<I',variant,len(variant)-4,zlib.crc32(variant[:-4]))
                bad=out/(name+'.at1labels')
                bad.write_bytes(variant)
                execute('disabled',bad)
            with self.assertRaises(ValueError):
                labels.font_asset(elf,{24})
            if os.environ.get('AGENT_OUT_DIR'):
                self.visual(captures,{'labels':wide},Path(os.environ['AGENT_OUT_DIR']))

    @staticmethod
    def visual(captures,report,destination):
        from PIL import Image,ImageDraw,ImageFont
        font=ImageFont.truetype(str(labels.FONT_FILE),16)
        rows=[r for r in report['labels'] if r['fit']]
        sheet=Image.new('RGB',(1060,70+len(rows)*152),(23,29,42)); draw=ImageDraw.Draw(sheet)
        draw.text((12,8),'PRODUCTION C++ / Days One / fitted source boxes / alpha0..128 / no game',font=font,fill='white')
        details=[]
        for i,row in enumerate(rows):
            dense=Image.frombytes('RGBA',(616,128),(captures/(str(row['index'])+'.rgba')).read_bytes())
            a=dense.getchannel('A'); lo,hi=a.getextrema(); assert lo==0 and hi<=128
            dense.putalpha(a.point([min(255,round(value*255/128)) for value in range(256)]))
            native=dense.resize((154,32),Image.Resampling.LANCZOS)
            y=60+i*152; draw.text((12,y),row['render']+' | '+row['sprite'],font=font,fill='white')
            sheet.paste(native,(12,y+28),native)
            sheet.paste(dense,(400,y),dense)
            # Pixel art2x is preview only; the retained right panel is actual 4x
            # shader input, not a low-resolution raster enlarged to4x.
            sheet.paste(native.resize((308,64),Image.Resampling.NEAREST),(12,y+69),native.resize((308,64),Image.Resampling.NEAREST))
            details.append(dict(index=row['index'],text=row['render'],raw_alpha_max=hi,dense_rgba_sha256=labels.sha((captures/(str(row['index'])+'.rgba')).read_bytes())))
        path=destination/'native-caption-runtime-proof.png'; sheet.save(path)
        return dict(png=str(path),rows=details,panels='actual C++4x; /4 Lanczos preview1x; integer2x preview')

if __name__=='__main__': unittest.main()
