"""Scoped CPU bitmap authoring tests; agent-storage only. No game/GPU writes."""
from pathlib import Path
import io
import json
import os
import struct
import sys
import tempfile
import unittest
import numpy as np
from PIL import Image
P=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(P/'tools'))
from extract_texture_localization import decode_tm2, ELF_SHA256, sha
from build_texture_localization import encode_bc3, author, build
FONT=P/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'


def tm2(colors=16):
    # Synthetic test image, not a retail identity/key witness.
    h=bytearray(64);h[:4]=b'TIM2';h[4]=4;struct.pack_into('<H',h,6,1)
    struct.pack_into('<IIIHH',h,16,48+512+colors*4,colors*4,512,48,colors)
    h[33]=1;h[34]=3;h[35]=4;struct.pack_into('<HH',h,36,32,32)
    struct.pack_into('<Q',h,40,(0x14<<20)|(5<<26)|(5<<30)|(1<<14))
    return bytes(h)+bytes([0x10])*512+b''.join(bytes((i*8%256,i*8%256,i*8%256,128 if i else 0)) for i in range(colors))


class TextureAuthoring(unittest.TestCase):
    def test_bounded_tm2_raw_gs_alpha_and_multibank_refusal(self):
        image,meta=decode_tm2(tm2())
        self.assertEqual(image.size,(32,32));self.assertEqual(image.getpixel((1,0)),(8,8,8,128))
        self.assertEqual(meta['alpha_extrema'],[0,128])
        with self.assertRaisesRegex(ValueError,'unsupported'):decode_tm2(tm2(32))
        with self.assertRaises(ValueError):decode_tm2(tm2()[:-1])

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

    def test_dds_bc3_dimensions_header_alpha_extrema_and_error(self):
        alpha=np.array([0,1,10,23,44,67,88,98,104,107,117,124,126,127,128,128],dtype=np.uint8).reshape(4,4)
        rgba=np.zeros((4,4,4),dtype=np.uint8);rgba[:,:,:3]=[81,81,120];rgba[:,:,3]=alpha
        source=Image.fromarray(rgba);data=encode_bc3(source)
        self.assertEqual(data[84:88],b'DXT5');self.assertEqual(struct.unpack_from('<I',data,20)[0],16)
        out=np.array(Image.open(io.BytesIO(data)).convert('RGBA'))
        self.assertEqual(out[:,:,3].max(),128);self.assertEqual(out[0,0,3],0)
        self.assertLessEqual(np.abs(alpha.astype(int)-out[:,:,3].astype(int)).max(),9)
        self.assertEqual(data,encode_bc3(source))
        with self.assertRaises(ValueError):encode_bc3(Image.new('RGBA',(5,4)))

    def test_author_preserves_nontext_uv_pixels_and_fits(self):
        source=Image.new('RGBA',(128,32),(255,255,255,0));source.putpixel((100,17),(1,2,3,77))
        regions=[dict(ja='合成',ru='Синтез',rect=[0,0,90,28])]
        master,checks,allowed=author(source,regions,FONT,4,'menu')
        original=np.array(source.resize((512,128),Image.Resampling.NEAREST))
        self.assertTrue(np.array_equal(np.array(master)[~allowed],original[~allowed]))
        self.assertTrue(checks[0]['fits']);self.assertLessEqual(master.getchannel('A').getextrema()[1],128)
        with self.assertRaisesRegex(ValueError,'overlapping'):author(source,regions*2,FONT,4,'menu')
        with self.assertRaisesRegex(ValueError,'outside'):author(source,[dict(ja='x',ru='x',rect=[127,0,8,10])],FONT,4,'menu')
        with self.assertRaisesRegex(ValueError,'fit'):author(source,[dict(ja='x',ru='Невместимый текст'*20,rect=[0,0,8,10])],FONT,4,'menu')

    def test_explicit_readable_minimum_refuses_silent_tiny_text(self):
        source=Image.new('RGBA',(128,32),(255,255,255,0))
        region=dict(ja='装備',ru='Снаряжение',rect=[0,0,48,25],
                    font_size=18,minimum_font_size=16)
        with self.assertRaisesRegex(ValueError,'fit'):
            author(source,[region],FONT,4,'menu')
        region['render']='Снаряж.'
        region['rect']=[0,0,90,25]
        _,checks,_=author(source,[region],FONT,4,'menu')
        self.assertGreaterEqual(checks[0]['native_font_px'],16)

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

    def test_unmapped_source_does_not_get_guessed_key(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get('AGENT_OBJ_DIR')) as td:
            q=Path(td);data=tm2();(q/'source.tm2').write_bytes(data)
            (q/'catalog.json').write_text(json.dumps(dict(elf_sha256=ELF_SHA256,entries=[dict(id='fixture',status='decoded',source_tm2='source.tm2',decoded_sha256=sha(data))])))
            (q/'recipe.json').write_text(json.dumps(dict(assets=[dict(id='fixture',style='menu',text_regions=[])])))
            (q/'keys.json').write_text(json.dumps(dict(rows=[])))
            with self.assertRaisesRegex(ValueError,'leave unsupported asset unmapped'):
                build(q,q/'recipe.json',q/'keys.json',FONT,q/'output')
            self.assertFalse((q/'output').exists())
            (q/'keys.json').write_text(json.dumps(dict(rows=[dict(id='fixture',key='filename-guessed-key',source_sha256=sha(data))])))
            with self.assertRaisesRegex(ValueError,'key witness'):
                build(q,q/'recipe.json',q/'keys.json',FONT,q/'output')

if __name__=='__main__':unittest.main()
