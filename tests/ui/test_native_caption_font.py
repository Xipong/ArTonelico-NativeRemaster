"""Production recipe -> dense glyph catalog -> original AOT seam -> CPU pixels."""
from __future__ import annotations

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import copy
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
import instrument_texture_label_units as hook
from test_native_texture_labels import write_consumers


class CaptionFontTests(unittest.TestCase):
    def test_menu_only_sizes_keep_shared_pc_and_battle_font(self):
        # Exercise the real recipe compiler with the private source/font
        # boundaries substituted. The shared em24 must survive even when no
        # menu row asks for it; the menu's own em22 choice must stay unchanged.
        binding,digest=labels.profile()
        source=binding['labels'][-1]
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
        self.assertEqual(selected,[{22,24}])
        self.assertEqual(result['labels'][0]['fit']['em'],22)

    def test_explicit_preset_and_legacy_are_separate(self):
        source=labels.profile()[0]['labels'][-1]
        r=dict(ja=source['ja'],rect=source['rect'],ru='Справка',native_preset=labels.PRESET)
        text,values,_,_,layout=labels.outline_a_fields(r,source,{})
        self.assertEqual((text,values[:2],values[4],layout),('Справка',[24,24],0,0))
        with self.assertRaises(ValueError): labels.fields(r,source)
        for patch in [dict(native_preset='unknown'),dict(native_layout='anywhere'),dict(fill_rgba=[1,2,3,128]),
                      dict(stroke_width=1),dict(letter_spacing=1),dict(minimum_font_size=25),dict(ru='\nСправка')]:
            with self.subTest(patch=patch), self.assertRaises(ValueError):
                labels.outline_a_fields(dict(r,**patch),source,{})

    def test_actual_font_producer_runtime_and_visual(self):
        required=('AT1_LABEL_GENERATED','AT1_LABEL_SOURCE_DIR','AT1_LABEL_RECIPES','AT1_LABEL_RPK','AT1_LABEL_FONT')
        if not all(os.environ.get(n) for n in required): self.skipTest('exact private sources/font required')
        generated,source_dir,recipes,rpk,font=(Path(os.environ[n]) for n in required)
        elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
        p,digest=labels.profile()
        baseline=labels.load(recipes)
        before=hook.snapshot(generated,elf)
        sources={f'unit_{u}.cpp':(generated/f'unit_{u}.cpp').read_text() for u in ('0005','0006')}
        hook.validate_complete_consumers(sources,elf.read_bytes())
        for unit in sources:
            with self.assertRaises(ValueError):
                hook.validate_complete_consumers(dict(sources,**{unit:sources[unit]+'// foreign body\n'}),elf.read_bytes())
        # A changed canonical UI insertion is admitted only after exact inverse
        # to the reviewed predecessor and forward reapplication. Stale r3 fails.
        import instrument_ui_text_units as ui
        original_insertion=ui.native_list_insertion()
        repaired=original_insertion+'    c.r[4].d[0] = c.r[19].d[0];\n'
        with mock.patch.object(ui,'native_list_insertion',return_value=repaired):
            with self.assertRaises(ValueError): hook.validate_complete_consumers(sources,elf.read_bytes())
            current=dict(sources)
            current['unit_0005.cpp']=current['unit_0005.cpp'].replace(original_insertion,repaired,1)
            hook.validate_complete_consumers(current,elf.read_bytes())
        with tempfile.TemporaryDirectory() as directory:
            out=Path(directory)
            edited=copy.deepcopy(baseline)
            bound={(s['asset_id'],s['ja'],tuple(s['rect'])) for s in p['labels']}
            for a in edited['assets']:
                for r in a['text_regions']:
                    if (a['id'],r['ja'],tuple(r['rect'])) in bound:
                        # Existing ru is the ONLY translation source. Restore the
                        # full accepted wording, not the old bitmap abbreviation.
                        r.pop('render',None)
                        for k in ('stroke_width','fill_rgba','outline_rgba','letter_spacing'): r.pop(k,None)
                        r.update(native_preset=labels.PRESET,native_layout='shared-title-left',font_size=24,
                                 minimum_font_size=24,padding=0,align='center')
            rp=out/'existing-recipes-A.json'; rp.write_text(json.dumps(edited,ensure_ascii=False))
            payload=out/'меню с пробелом.at1labels'
            # Public production CLI, including report and --font, not a private raster script.
            report_path=out/'catalog-report.json'
            cmd=[sys.executable,str(ROOT/'tools/build_native_labels.py'),'--recipes',str(rp),'--source-dir',str(source_dir),
                 '--elf',str(elf),'--rpk',str(rpk),'--output',str(payload),'--report',str(report_path),'--font',str(font)]
            run=subprocess.run(cmd,text=True,capture_output=True,timeout=60)
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)
            report=json.loads(report_path.read_text())
            self.assertEqual(report['count'],11); self.assertEqual(report['font']['sha256'],labels.FONT_SHA)
            self.assertEqual(report['font']['faces'][0]['glyphs'],161)
            raw=payload.read_bytes()
            self.assertEqual(raw[:8],labels.MAGIC2)
            # Independently decode the producer glyph bytes and compare to the
            # user-approved study's per-glyph hashes, not its rendered labels.
            at=labels.HEADER.size+labels.FONT_HEADER.size
            em,ascent,descent,count=labels.FACE.unpack_from(raw,at); at+=labels.FACE.size
            self.assertEqual((em,count),(24,161)); glyph_offsets={}; hashes={}
            for _ in range(count):
                offset=at
                c,x,y,advance,w,h,size=labels.GLYPH.unpack_from(raw,at); at+=labels.GLYPH.size
                glyph_offsets[c]=offset
                self.assertEqual(size,w*h)
                hashes[chr(c)]=hashlib.sha256(raw[at:at+size]).hexdigest(); at+=size
            rows_begin=at
            reference=Path(os.environ.get('AT1_LABEL_ART_EVIDENCE',font.parent.parent/'outline-refinement/outline-refinement-evidence.json'))
            approved=json.loads(reference.read_text())
            for row in approved['rows']:
                for placement in row['layout']['placements']:
                    self.assertEqual(hashes[placement['char']],placement['glyph_raster_sha256'])
            hook.instrument(generated,out/'aot',elf,before)
            write_consumers(out/'aot',out,elf,p,digest)
            binary=out/'caption-test'
            compile_cmd=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
                '-Wno-unused-label','-Wno-attributes','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                '-fno-omit-frame-pointer','-no-pie','-I'+str(out),'-I'+str(ROOT/'native'),
                '-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/ui/native_caption_font_test.cpp'),
                str(ROOT/'native/at1_texture_labels.cpp'),'-o',str(binary)]
            build=subprocess.run(compile_cmd,text=True,capture_output=True,timeout=90)
            self.assertEqual(build.returncode,0,build.stdout+build.stderr)
            cases=[]
            captures=out/'captures'; captures.mkdir()
            def execute(mode,path,capture=False):
                env=dict(os.environ); env.pop('PS2_AT1_NATIVE_LABELS',None); env.pop('AT1_CAPTION_CAPTURE_DIR',None)
                if path: env['PS2_AT1_NATIVE_LABELS']=str(path)
                if capture: env['AT1_CAPTION_CAPTURE_DIR']=str(captures)
                r=subprocess.run([str(binary),str(elf),mode],env=env,text=True,capture_output=True,timeout=30)
                self.assertEqual(r.returncode,0,r.stdout+r.stderr)
                result=json.loads(r.stdout); cases.append(dict(mode=mode,path=path.name if path else None,**result)); return result
            execute('enabled',payload)
            result=execute('all',payload,True)
            outcomes={r['index']:bool(r['submitted']) for r in result['rows']}
            self.assertEqual(outcomes,{r['index']:r['fit'] is not None for r in report['labels']})
            execute('disabled',None)
            # Genuine edit with different ASCII/RU glyphs, same source identity,
            # explicit size bounds and full provider; no label bitmap regeneration.
            revised=copy.deepcopy(edited)
            help_region=next(r for a in revised['assets'] if a['id']=='r2269-m8' for r in a['text_regions'] if r['ja']=='ヘルプ')
            help_region.update(ru='Ёж AV fi!?',font_size=16,minimum_font_size=16)
            edit_path=out/'edited.json'; edit_path.write_text(json.dumps(revised,ensure_ascii=False))
            edit_payload=out/'edited.at1labels'; edit_report=labels.compile_labels(edit_path,source_dir,elf,rpk,edit_payload,font=font)
            self.assertIsNotNone(edit_report['labels'][-1]['fit'])
            execute('edited',edit_payload)
            # A fixed24 Help in original68x25 is honestly refused, not squeezed.
            help_region.update(ru='Справка',font_size=24,minimum_font_size=24,native_layout='original')
            overflow_path=out/'original-box.json'; overflow_path.write_text(json.dumps(revised,ensure_ascii=False))
            overflow=out/'overflow.at1labels'; labels.compile_labels(overflow_path,source_dir,elf,rpk,overflow,font=font)
            execute('overflow',overflow)
            bads={'trailing':raw+b'!','truncated':raw[:-1],'format':b'AT1LBL3\0'+raw[8:]}
            tail=raw[:-4]+b'!'; bads['trailing-valid-crc']=tail+struct.pack('<I',zlib.crc32(tail))
            blank=bytearray(raw); go=glyph_offsets[ord('Ё')]; size=labels.GLYPH.unpack_from(raw,go)[-1]
            blank[go+labels.GLYPH.size:go+labels.GLYPH.size+size]=bytes(size)
            struct.pack_into('<I',blank,len(blank)-4,zlib.crc32(blank[:-4])); bads['empty-glyph']=bytes(blank)
            def corrupt(name,offset,value):
                v=bytearray(raw); struct.pack_into('<I',v,offset,value); struct.pack_into('<I',v,len(v)-4,zlib.crc32(v[:-4])); bads[name]=bytes(v)
            corrupt('font-sha',76,0); corrupt('scale',108,2); corrupt('face-count',112,26)
            corrupt('glyph-count',128,160); corrupt('scalar',glyph_offsets[ord('Ё')],0x402)
            corrupt('glyph-bounds',glyph_offsets[ord('ё')]+16,0xffffffff)
            corrupt('preset',rows_begin,9); corrupt('layout',rows_begin+4,9)
            corrupt('geometry',rows_begin+8+20,400)
            corrupt('font-em',rows_begin+8+4,33)
            for name,data in bads.items():
                bad=out/(name+'.at1labels'); bad.write_bytes(data); execute('disabled',bad)
            with self.assertRaises(ValueError): labels.font_asset(elf,{24})
            self.assertEqual(hook.inventory(generated),before['files'])
            destination=Path(os.environ.get('AGENT_OUT_DIR',out))
            proof=self.visual(captures,report,destination)
            receipt=dict(status='passed',catalog=report,cases=cases,producer_command=cmd,compile_command=compile_cmd,
                glyph_hashes_equal_accepted_study=True,visual=proof,game_launched=False,
                controlled_boundaries=['SDK submit','final original sprite raster','source-certified parent frame fixture','native canvas sink'],
                sources={str(p.relative_to(ROOT)):labels.sha(p.read_bytes()) for p in
                    [ROOT/'native/at1_texture_labels.cpp',ROOT/'native/at1_texture_labels.hpp',ROOT/'native/at1_native_ui.hpp',
                     ROOT/'tools/build_native_labels.py',ROOT/'tools/instrument_texture_label_units.py',
                     ROOT/'config/game-bindings/slps-25604-texture-labels.json',Path(__file__),ROOT/'tests/ui/native_caption_font_test.cpp']})
            (destination/'native-caption-font-checks.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n')
            print(json.dumps(dict(outcomes=outcomes,cases=len(cases),proof=proof),ensure_ascii=False))

    @staticmethod
    def visual(captures,report,destination):
        from PIL import Image,ImageDraw,ImageFont
        font=ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf',16)
        rows=[r for r in report['labels'] if r['fit']]
        sheet=Image.new('RGB',(1060,70+len(rows)*152),(23,29,42)); draw=ImageDraw.Draw(sheet)
        draw.text((12,8),'PRODUCTION C++ / embedded Rodin A / em24 / alpha0..128 / no game',font=font,fill='white')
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
