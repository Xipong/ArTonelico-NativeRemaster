"""Scoped CPU bitmap authoring tests; agent-storage only. No game/GPU writes."""
from pathlib import Path
import io
import json
import os
import struct
import sys
import tempfile
import unittest
import subprocess
import numpy as np
from PIL import Image
P=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(P/'tools'))
from extract_texture_localization import ELF_SHA256, sha
from build_texture_localization import encode_bc3
FONT=P/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'


def tm2(colors=16):
    # Synthetic test image, not a retail identity/key witness.
    h=bytearray(64);h[:4]=b'TIM2';h[4]=4;struct.pack_into('<H',h,6,1)
    struct.pack_into('<IIIHH',h,16,48+512+colors*4,colors*4,512,48,colors)
    h[33]=1;h[34]=3;h[35]=4;struct.pack_into('<HH',h,36,32,32)
    struct.pack_into('<Q',h,40,(0x14<<20)|(5<<26)|(5<<30)|(1<<14))
    return bytes(h)+bytes([0x10])*512+b''.join(bytes((i*8%256,i*8%256,i*8%256,128 if i else 0)) for i in range(colors))


class TextureAuthoring(unittest.TestCase):
    def test_bc3_alpha_palette_ties_and_packing_across_block_rows(self):
        # Exercise every endpoint distance, every input inside each interval
        # and both zeros and nonzero endpoints. Decode the produced selectors.
        rgba = np.zeros((256*4, 19*4, 4), dtype=np.uint8)
        expected = bytearray()
        for distance in range(256):
            low = 255-distance if distance%2 else 0
            high = low+distance
            palette = [high,low]+[((7-i)*high+i*low)//7 for i in range(1,7)]
            for column in range(19):
                values = [low,high]+[low+min(distance,column*14+i) for i in range(14)]
                rgba[distance*4:distance*4+4,column*4:column*4+4,3] = np.reshape(values,(4,4))
                indices = [min(range(8),key=lambda i: abs(palette[i]-v)) for v in values]
                bits = sum(idx << (3*i) for i,idx in enumerate(indices))
                expected.extend(bytes([high,low])+bits.to_bytes(6,'little'))
        blocks = encode_bc3(Image.fromarray(rgba))[128:]
        actual = b''.join(blocks[offset:offset+8] for offset in range(0,len(blocks),16))
        self.assertEqual(actual,expected)

    def test_build_and_inspect_a_translated_menu_texture(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw = tm2()
            source = root / 'source.tm2'
            source.write_bytes(raw)
            identity = dict(id='menu', status='decoded', source_tm2=source.name, decoded_sha256=sha(raw),
                            root_ordinal=0, root_name='fpack/menu.fp', member_ordinal=0,
                            member_name='menu.tm2.lzr', extent_sha256=sha(raw), offset=0, size=len(raw))
            catalog = root / 'catalog.json'
            catalog.write_text(json.dumps(dict(elf_sha256=ELF_SHA256, entries=[identity])))
            recipe, keys = root / 'recipes.json', root / 'keys.json'
            region = dict(ja='合成', ru='Да', rect=[0, 0, 24, 24])
            recipe.write_text(json.dumps(dict(assets=[dict(id='menu', style='menu', text_regions=[region])])))
            command = [sys.executable, P / 'tools/build_texture_localization.py', '--source-dir', root,
                       '--recipes', recipe, '--key-witness', keys, '--font', FONT]
            for witness in ([], [dict(id='menu', key='guessed', source_sha256=sha(raw))]):
                keys.write_text(json.dumps(dict(rows=witness)))
                rejected = root / 'rejected'
                result = subprocess.run([*command, '--output', rejected], capture_output=True, text=True, timeout=30)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('missing native-source key witness', result.stderr)
                self.assertFalse(rejected.exists())

            key = '123-456-00000014'
            keys.write_text(json.dumps(dict(rows=[dict(id='menu', key=key, source_sha256=sha(raw))])))
            output = root / 'authored'
            result = subprocess.run([*command, '--output', output], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            delivery = output / 'delivery'
            manifest = json.loads((delivery / 'texture-localization.json').read_text())
            row, = manifest['textures']
            stamped = delivery / row['path']
            self.assertEqual(row['key'], key)
            self.assertEqual(row['text_regions'], [region])
            self.assertEqual(row['sha256'], sha(stamped.read_bytes()))
            with Image.open(stamped) as dds, Image.open(output / 'masters/menu-ru.png') as master:
                self.assertEqual(dds.size, (128, 128))
                self.assertEqual(dds.convert('RGBA').getchannel('A').getextrema(), (0, 128))
                self.assertEqual(master.getpixel((124, 124)), (8, 8, 8, 128))
                self.assertEqual(master.getpixel((120, 124)), (0, 0, 0, 0))
            self.assertEqual(source.read_bytes(), raw)
            region.update(ru='Снаряжение и предметы', rect=[0, 0, 8, 10], minimum_font_size=16)
            recipe.write_text(json.dumps(dict(assets=[dict(id='menu', style='menu', text_regions=[region])])))
            rejected = root / 'oversized-caption'
            result = subprocess.run([*command, '--output', rejected], capture_output=True, text=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('fit', result.stderr)
            self.assertFalse(rejected.exists())


    @unittest.skipUnless(os.environ.get('AT1_TEXTURE_AUTHORING_DELIVERY'),'set AT1_TEXTURE_AUTHORING_DELIVERY for private actual outputs')
    def test_actual_delivery_strict_exporter_manifest_and_dds_readback(self):
        import package_port
        q=Path(os.environ['AT1_TEXTURE_AUTHORING_DELIVERY'])
        doc=package_port.texture_locale_manifest((q/'texture-localization.json').read_bytes())
        expected={'texture-localization.json'}
        for row in doc['textures']:
            expected.add(row['path']);data=(q/row['path']).read_bytes()
            self.assertEqual(len(data),row['size']);self.assertEqual(sha(data),row['sha256'])
            image=Image.open(io.BytesIO(data)).convert('RGBA')
            self.assertEqual(image.size,(row['width'],row['height']))
            self.assertEqual(image.getchannel('A').getextrema(),(0,128))
            self.assertEqual(row['width']//row['source_width'],4)
            self.assertEqual(row['height']//row['source_height'],4)
        self.assertEqual(expected,{p.relative_to(q).as_posix() for p in q.rglob('*') if p.is_file()})
        self.assertFalse(any(p.is_symlink() for p in q.rglob('*')))


if __name__=='__main__':unittest.main()
