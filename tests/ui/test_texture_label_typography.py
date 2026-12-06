"""Exercise Russian texture authoring from a JSON recipe through delivery DDS files."""
from collections import Counter
import io
import json
import os
from pathlib import Path
import struct
import sys
import subprocess
import tempfile
import unittest

import numpy as np
from PIL import Image, ImageDraw, ImageFont

P = Path(__file__).resolve().parents[2]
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
    def test_build_json_recipe_reaches_production_pixels_and_validation(self):
        # Synthetic, explicitly NOT a retail/native-key witness. Tests only the
        # real JSON -> build -> author -> DDS/proof/report path with no mocks.
        with tempfile.TemporaryDirectory() as td:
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
            (q/'keys.json').write_text(json.dumps(dict(rows=[dict(id='fixture',source_sha256=sha(data),key='1-2-00000000')])))
            def build(name, fields):
                recipe['assets'][0]['text_regions'] = [dict(region, **fields)]
                (q/'recipes.json').write_text(json.dumps(recipe))
                return subprocess.run([sys.executable, P/'tools/build_texture_localization.py',
                                       '--source-dir', q, '--recipes', q/'recipes.json',
                                       '--key-witness', q/'keys.json', '--font', FONT, '--output', q/name],
                                      capture_output=True, text=True, timeout=60)

            boxes = []
            for align in ('left', 'center', 'right'):
                result = build(align, {'align': align})
                self.assertEqual(result.returncode, 0, result.stderr)
                master = Image.open(q/align/'masters/fixture-ru.png').convert('RGBA')
                delivered = Image.open(q/align/'delivery/textures/1-2-00000000.dds').convert('RGBA')
                self.assertEqual(master.size, (512,128))
                self.assertEqual(delivered.size, master.size)
                raw = np.asarray(master)
                alpha = np.asarray(delivered.getchannel('A'))
                self.assertFalse(alpha[raw[:,:,3] == 0].any())
                self.assertLessEqual(int(np.abs(raw[:,:,3].astype(int) - alpha.astype(int)).max()), 9)
                for color in (region['fill_rgba'], region['outline_rgba']):
                    self.assertTrue((raw == color).all(axis=2).any())
                boxes.append(master.getchannel('A').getbbox())
                self.assertTrue((q/align/'proofs/fixture-before-after.png').is_file())
            self.assertLess(boxes[0][0], boxes[1][0])
            self.assertLess(boxes[1][0], boxes[2][0])
            for n, change in enumerate([{'align': 'side'}, {'padding': True},
                                        {'fill_rgba': [255, 100, 90, 255]},
                                        {'ru': 'Атака' * 40}, {'ru': 'е\u0301', 'letter_spacing': 1}]):
                target = f'refused-{n}'
                self.assertNotEqual(build(target, change).returncode, 0)
                self.assertFalse((q/target/'delivery').exists())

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
        if not os.getenv('AGENT_OUT_DIR'):
            return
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
