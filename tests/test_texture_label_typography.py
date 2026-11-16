"""Focused production bitmap typography/BC3 tests. No game, native build or GPU.

Run under agent-storage; optional AT1_TEXTURE_TYPOGRAPHY_PRIVATE_ROOT checks the
read-only 15-atlas baseline and writes only a compact witness to AGENT_OUT_DIR.
"""
from collections import Counter
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
from PIL import Image, ImageDraw, ImageFont

P = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(P/'tools'))
import build_texture_localization as builder
from extract_texture_localization import ELF_SHA256, decode_tm2, preview_rgba, sha

FONT = P/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'
# Independent legacy oracle: deliberately do not use the production style table
# or its layout helpers. Old recipes must remain pixel-identical, not just fit.
COLORS = {
    'ring': ((81,81,120,128), (255,255,255,88)),
    'map': ((65,55,140,128), (255,255,255,128)),
    'config': ((81,81,120,128), (255,255,255,128)),
    'wm': ((255,255,255,128), (74,34,182,66)),
    'wm_dim': ((185,186,244,128), (1,1,1,128)),
    'plain': ((255,255,255,128), (255,255,255,128)),
    'battle': ((255,255,255,128), (0,0,0,128)),
    'battle_purple': ((248,231,255,128), (52,1,214,127)),
    'result': ((0,108,255,128), (255,255,255,128)),
    'menu': ((81,96,131,128), (212,220,243,128)),
}


def legacy_author(source, regions, fontpath, scale, style):
    master = source.resize((source.width*scale, source.height*scale), Image.Resampling.NEAREST)
    transparent = Counter(p for p in source.get_flattened_data() if p[3] == 0).most_common(1)[0][0]
    d = ImageDraw.Draw(master)
    for r in regions:
        x,y,w,h = r['rect']; stroke = round(r.get('stroke_width',1)*scale)
        text = r.get('render',r['ru'])
        for px in range(round(r.get('font_size',18)*scale), round(r.get('minimum_font_size',8)*scale)-1, -1):
            font = ImageFont.truetype(str(fontpath),px)
            box = d.multiline_textbbox((0,0),text,font=font,spacing=0,stroke_width=stroke)
            bw,bh = box[2]-box[0],box[3]-box[1]
            if bw <= (w-2)*scale and bh <= (h-2)*scale:
                break
        else:
            raise ValueError('legacy text does not fit')
        master.paste(transparent,(x*scale,y*scale,(x+w)*scale,(y+h)*scale))
        fill,outline = COLORS.get(style,COLORS['menu'])
        d.multiline_text((x*scale+scale-box[0], y*scale+(h*scale-bh)//2-box[1]),
                         text,font=font,spacing=0,fill=fill,stroke_width=stroke,stroke_fill=outline)
    return master


class TextureLabelTypography(unittest.TestCase):
    def setUp(self):
        self.source = Image.new('RGBA',(160,64),(17,23,31,0))
        self.source.putpixel((159,63),(4,8,12,77))
        self.region = dict(ja='攻撃',ru='Атака',rect=[8,7,140,46],font_size=22,minimum_font_size=22)

    def render(self, **overrides):
        return builder.author(self.source,[dict(self.region,**overrides)],FONT,4,'ring')

    def test_defaults_are_legacy_pixel_exact_all_styles_scales_multiline(self):
        regions = [dict(self.region,ru='Атака\nAV fi',font_size=18,minimum_font_size=12),
                   dict(ja='x',ru='Немо',rect=[1,54,80,10],font_size=12,minimum_font_size=8,stroke_width=0)]
        for style in [*COLORS,'unknown-legacy-style']:
            for scale in (1,2,4):
                with self.subTest(style=style,scale=scale):
                    expected = legacy_author(self.source,regions,FONT,scale,style)
                    actual,checks,_ = builder.author(self.source,regions,FONT,scale,style)
                    self.assertEqual(actual.tobytes(),expected.tobytes())
                    explicit = [dict(r,align='left',padding=1,letter_spacing=0,
                                     fill_rgba=COLORS.get(style,COLORS['menu'])[0],
                                     outline_rgba=COLORS.get(style,COLORS['menu'])[1]) for r in regions]
                    self.assertEqual(actual.tobytes(),builder.author(self.source,explicit,FONT,scale,style)[0].tobytes())
                    self.assertTrue(all(c['raster_within_padding'] for c in checks))
        font,box,spacing = builder.fit_text('Атака',FONT,[0,0,140,46],4,22,22,1)
        self.assertEqual(font.size,88)
        self.assertEqual(spacing,0)
        self.assertGreater(box[2]-box[0],0)

    def test_fill_outline_execute_independently_without_palette_clamping(self):
        fill,outline = [249,97,13,103],[21,204,73,57]
        master,checks,_ = self.render(fill_rgba=fill,outline_rgba=outline,stroke_width=2)
        pixels = set(master.get_flattened_data())
        self.assertIn(tuple(fill),pixels)
        self.assertIn(tuple(outline),pixels)
        self.assertEqual(checks[0]['fill_rgba'],fill)
        self.assertEqual(checks[0]['outline_rgba'],outline)
        default = self.render()[0]
        for kwargs in ({'fill_rgba':fill},{'outline_rgba':outline}):
            self.assertNotEqual(default.tobytes(),self.render(**kwargs)[0].tobytes())
        self.assertLessEqual(master.getchannel('A').getextrema()[1],128)

    def test_alignment_padding_and_multiline_execute_with_same_metrics(self):
        boxes = []
        for align in ('left','center','right'):
            master,checks,allowed = self.render(align=align,padding=4,ru='Атака\nНемо',
                                                rect=[8,1,140,62])
            b = checks[0]['raster_bbox']; boxes.append(b)
            self.assertTrue(4 <= b[0] < b[2] <= 136)
            self.assertTrue(4 <= b[1] < b[3] <= 58)
            self.assertTrue(np.array_equal(np.asarray(master)[~allowed],
                np.asarray(self.source.resize(master.size,Image.Resampling.NEAREST))[~allowed]))
        self.assertLess(boxes[0][0],boxes[1][0]); self.assertLess(boxes[1][0],boxes[2][0])
        a = self.render(padding=1)[1][0]['raster_bbox']
        b = self.render(padding=5)[1][0]['raster_bbox']
        self.assertEqual(b[0]-a[0],4)
        self.assertEqual(b[2]-a[2],4)

    def test_tracking_keeps_glyph_shapes_advances_and_no_image_stretch(self):
        rendered = []
        resize = Image.Image.resize
        calls = []
        def record(image, *args, **kwargs):
            calls.append(image)
            return resize(image,*args,**kwargs)
        with patch.object(Image.Image,'resize',record):
            for tracking in (1,3):
                master,checks,_ = self.render(ru='Н Н',stroke_width=0,letter_spacing=tracking,padding=3)
                self.assertEqual(checks[0]['native_font_px'],22)
                alpha = np.asarray(master.getchannel('A'))[:220,:600]
                occupied = np.flatnonzero(alpha.any(axis=0))
                groups = np.split(occupied,np.flatnonzero(np.diff(occupied)>1)+1)
                self.assertEqual(len(groups),2)
                glyphs = [alpha[:,g[0]:g[-1]+1] for g in groups]
                rendered.append((groups,glyphs))
        self.assertEqual(calls,[self.source,self.source]) # only the source atlas is scaled
        for first,second in zip(rendered[0][1],rendered[1][1]):
            self.assertTrue(np.array_equal(first,second))
        self.assertEqual(rendered[1][0][0][0]-rendered[0][0][0][0],0)
        self.assertEqual(rendered[1][0][1][0]-rendered[0][0][1][0],16) # 2 gaps * 2 source px * 4x
        narrow = self.render(ru='Атака',letter_spacing=-1)[1][0]['ink_size'][0]
        wide = self.render(ru='Атака',letter_spacing=1)[1][0]['ink_size'][0]
        self.assertAlmostEqual(wide-narrow,8)

    def test_strict_recipe_fields_reject_bool_float_range_and_bad_alignment(self):
        invalid = {
            'fill_rgba': [True,None,'red',[],[1,2,3],[1,2,3,4,5],[1,2,3,129],[-1,2,3,4],[256,2,3,4],[1.,2,3,4],[True,2,3,4]],
            'outline_rgba': [False,[1,2,3,255],[1,2,3,True]],
            'align': [True,None,0,'justify','LEFT'],
            'padding': [True,False,None,1.,-1,'2'],
            'letter_spacing': [True,False,None,1.,'2'],
        }
        for field,values in invalid.items():
            for value in values:
                with self.subTest(field=field,value=value), self.assertRaisesRegex(ValueError,field):
                    self.render(**{field:value})
        with self.assertRaisesRegex(ValueError,'scale'):
            builder.author(self.source,[self.region],FONT,True,'plain')
        for field in ('font_size','minimum_font_size','stroke_width'):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError,field):
                self.render(**{field:True})

    def test_minimum_failure_no_rewording_and_explicit_short_form(self):
        canonical = 'Сменить песню'
        original = self.source.tobytes()
        region = dict(self.region,ru=canonical,rect=[8,7,70,35],font_size=22,minimum_font_size=20)
        with self.assertRaisesRegex(ValueError,'minimum 20px'):
            builder.author(self.source,[region],FONT,4,'ring')
        region['render'] = 'Петь'
        master,checks,_ = builder.author(self.source,[region],FONT,4,'ring')
        self.assertEqual(checks[0]['ru'],canonical)
        self.assertEqual(checks[0]['rendered_ru'],'Петь')
        self.assertGreaterEqual(checks[0]['native_font_px'],20)
        self.assertEqual(self.source.tobytes(),original)
        self.assertEqual(master.size,(640,256))
        with self.assertRaisesRegex(ValueError,'minimum_font_size'):
            self.render(minimum_font_size=23)
        # A fractional source minimum must not round down to an unreadable size.
        font,_,_ = builder.fit_text('Атака',FONT,[0,0,140,46],4,22,21.9,1)
        self.assertGreaterEqual(font.size/4,21.9)

    def test_tracked_shaping_refuses_instead_of_detaching_or_reordering(self):
        for text in ('е\u0301','سلام','क','日','a\u200db'):
            with self.subTest(text=text), self.assertRaisesRegex(ValueError,'letter_spacing supports'):
                self.render(ru=text,letter_spacing=1)
        for tracking in (-1,1):
            for align in ('left','center','right'):
                _,checks,_ = self.render(ru='Й AV\nНемо',letter_spacing=tracking,align=align,padding=3,
                                        rect=[8,1,140,62],font_size=18,minimum_font_size=18)
                self.assertTrue(checks[0]['raster_within_padding'])

    def test_bc3_linear_size_raw_alpha_and_transparent_edges_reproducible(self):
        master,_,_ = self.render(fill_rgba=[251,117,31,103],outline_rgba=[3,29,207,57],letter_spacing=1)
        data = builder.encode_bc3(master)
        self.assertEqual(data,builder.encode_bc3(master))
        self.assertEqual(data[84:88],b'DXT5')
        self.assertTrue(struct.unpack_from('<I',data,8)[0] & 0x80000)
        self.assertEqual(struct.unpack_from('<I',data,20)[0],master.width*master.height)
        decoded = Image.open(io.BytesIO(data)).convert('RGBA')
        a,b = np.asarray(master.getchannel('A')),np.asarray(decoded.getchannel('A'))
        self.assertEqual(decoded.size,master.size)
        self.assertLessEqual(int(b.max()),128)
        self.assertFalse(b[a==0].any())
        self.assertLessEqual(int(np.abs(a.astype(int)-b.astype(int)).max()),9)

    def test_build_json_recipe_reaches_production_pixels_and_validation(self):
        # Synthetic, explicitly NOT a retail/native-key witness. Tests only the
        # real JSON -> build -> author -> DDS/proof/report path with no mocks.
        with tempfile.TemporaryDirectory(dir=os.environ['AGENT_OBJ_DIR']) as td:
            q = Path(td)
            header = bytearray(64); header[:4]=b'TIM2'; header[4]=4
            struct.pack_into('<H',header,6,1)
            size = 128*32//2
            struct.pack_into('<IIIHH',header,16,48+size+64,64,size,48,16)
            header[33]=1; header[34]=3; header[35]=4
            struct.pack_into('<HH',header,36,128,32)
            data = bytes(header)+bytes(size)+bytes((17,23,31,0))*16
            (q/'fixture.tm2').write_bytes(data)
            row = dict(id='fixture',status='decoded',source_tm2='fixture.tm2',decoded_sha256=sha(data),
                       member_name='synthetic',root_ordinal=0,root_name='synthetic',member_ordinal=0,
                       extent_sha256=sha(data),offset=0,size=len(data))
            (q/'catalog.json').write_text(json.dumps(dict(elf_sha256=ELF_SHA256,entries=[row])))
            region = dict(ja='fixture',ru='Атака',rect=[0,0,128,32],font_size=22,minimum_font_size=22,
                          fill_rgba=[249,97,13,103],outline_rgba=[21,204,73,57],
                          align='right',padding=3,letter_spacing=1)
            recipe = dict(assets=[dict(id='fixture',style='ring',scale=4,text_regions=[region])])
            (q/'recipes.json').write_text(json.dumps(recipe))
            (q/'keys.json').write_text(json.dumps(dict(rows=[dict(id='fixture',source_sha256=sha(data),key='1-2-00000000')])))
            report = builder.build(q,q/'recipes.json',q/'keys.json',FONT,q/'fresh')
            check = report['checks'][0]['textfit'][0]
            for field in ('fill_rgba','outline_rgba','align','padding','letter_spacing'):
                self.assertEqual(check[field],region[field])
            master = Image.open(q/'fresh/masters/fixture-ru.png').convert('RGBA')
            expected = builder.author(decode_tm2(data)[0],[region],FONT,4,'ring')[0]
            self.assertEqual(master.tobytes(),expected.tobytes())
            self.assertTrue((q/'fresh/proofs/fixture-before-after.png').is_file())
            self.assertFalse(report['actual_gpu_or_game_run'])

    @unittest.skipUnless(os.environ.get('AT1_TEXTURE_TYPOGRAPHY_PRIVATE_ROOT'),'optional read-only private baseline')
    def test_private_fifteen_atlas_eighty_region_legacy_and_render_witness(self):
        q = Path(os.environ['AT1_TEXTURE_TYPOGRAPHY_PRIVATE_ROOT'])
        recipes = json.loads((q/'work-next/recipes.json').read_text())['assets']
        font = q/'work-next/Bahnschrift-Condensed700.ttf'
        rows = []
        for recipe in recipes:
            base = q/recipe.get('source_subdir','')
            entries = json.loads((base/'catalog.json').read_text())['entries']
            row = next(r for r in entries if r.get('id')==recipe['id'])
            source = decode_tm2((base/row['source_tm2']).read_bytes())[0]
            regions,scale,style = recipe['text_regions'],recipe.get('scale',4),recipe['style']
            expected = legacy_author(source,regions,font,scale,style)
            master,checks,allowed = builder.author(source,regions,font,scale,style)
            self.assertEqual(master.tobytes(),expected.tobytes(),recipe['id'])
            rows.append(dict(id=recipe['id'],regions=len(checks),master_sha256=sha(master.tobytes()),
                             legacy_pixel_exact=True,raster_within_padding=all(c['raster_within_padding'] for c in checks)))
        self.assertEqual((len(rows),sum(r['regions'] for r in rows)),(15,80))
        # Small real-font specimen using the production author and DDS encoder.
        source = Image.new('RGBA',(160,104),(17,23,31,0))
        regions = [dict(ja='攻撃',ru='Атака',rect=[0,0,160,34],font_size=22,minimum_font_size=20,
                        fill_rgba=[249,181,72,128],outline_rgba=[32,24,72,104],align='center',padding=3,letter_spacing=1),
                   dict(ja='ヘルプ',ru='Справка',rect=[0,35,160,34],font_size=22,minimum_font_size=20,
                        fill_rgba=[220,240,255,128],outline_rgba=[47,49,117,88],align='right',padding=3,letter_spacing=0),
                   dict(ja='x',ru='Й AV fi',rect=[0,70,160,34],font_size=22,minimum_font_size=20,
                        fill_rgba=[206,255,202,103],outline_rgba=[22,75,48,57],align='left',padding=3,letter_spacing=-1)]
        master,checks,_ = builder.author(source,regions,font,4,'menu')
        dds = builder.encode_bc3(master)
        decoded = Image.open(io.BytesIO(dds)).convert('RGBA')
        aa,bb = np.asarray(master.getchannel('A')),np.asarray(decoded.getchannel('A'))
        error = int(np.abs(aa.astype(int)-bb.astype(int)).max())
        self.assertLessEqual(error,9); self.assertFalse(bb[aa==0].any())
        out = Path(os.environ['AGENT_OUT_DIR'])
        builder.proof_sheet(source,master,decoded,'TYPOGRAPHY / real condensed outlines / static CPU only').save(out/'typography-proof.png')
        # Human-readable raw 4x specimen, not an unrelated renderer/mockup.
        shown = preview_rgba(master)
        display = Image.new('RGB',shown.size,(29,31,39)); display.paste(shown,(0,0),shown)
        display.save(out/'typography-4x.png')
        (out/'typography-witness.json').write_text(json.dumps(dict(
            baseline_assets=len(rows),baseline_regions=sum(r['regions'] for r in rows),
            legacy_pixel_exact=True,baseline=rows,font_sha256=sha(font.read_bytes()),
            specimen=checks,raw_alpha_extrema=list(decoded.getchannel('A').getextrema()),
            bc3_max_alpha_error=error,transparent_edges_preserved=True,
            actual_game_or_gpu=False),ensure_ascii=False,indent=2)+'\n')


if __name__ == '__main__':
    unittest.main()
