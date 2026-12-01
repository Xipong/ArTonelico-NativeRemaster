"""Independent retail atlas identity gate for native speaker colors and images.

Name rendering is exercised by ui/test_native_name_source.py. This gate keeps
its actual RPK crop/color oracle and skips explicitly when private art is absent.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
PRIVATE=Path(os.environ.get('AT1_PRIVATE_ROOT','/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
ELF=Path(os.environ.get('AT1_ELF',PRIVATE/'retail-files/SLPS_256.04'))
sys.path.insert(0,str(ROOT/'tools'))

class NameAtlasTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths=(ELF,Path(os.environ.get('AT1_RPK',PRIVATE/'retail-files/RPK.BIN')))
        if not all(path.is_file() for path in paths):
            raise unittest.SkipTest('actual name atlas gate requires AT1_ELF and AT1_RPK')
        cls.directory=tempfile.TemporaryDirectory(prefix='native-name-atlas-')
        cls.addClassCleanup(cls.directory.cleanup);cls.out=Path(cls.directory.name)

    def test_actual_atlas_identities(self):
        import artonelico_resources as resources
        catalog_path=Path(os.environ.get('AT1_UI_SOURCE_CATALOG',
                                        PRIVATE/'localization/ru-opening/delivery/basic-ui-ru.source-bound.json'))
        if not catalog_path.is_file():
            self.skipTest('requires AT1_UI_SOURCE_CATALOG for existing editable speaker names')
        elf=ELF.read_bytes()
        rpk=Path(os.environ.get('AT1_RPK',PRIVATE/'retail-files/RPK.BIN'))
        entries=resources.read_elf_index(elf,rpk.stat().st_size)
        fp_entry=next(x for x in entries if x.name=='fpack/chara_name.fp')
        with rpk.open('rb') as f:f.seek(fp_entry.offset);fp=f.read(fp_entry.size)
        catalog=json.loads(catalog_path.read_text())
        approved={int(r['offset_hex'],16):r for r in catalog['records']}
        def cstr(va):
            off=va-0xff000
            return elf[off:elf.index(b'\0',off)]
        # Captions read directly from the retained original atlas crop montage.
        # These hash pins check the SAME pixels, not OCR or a same-index guess.
        bindings=[(1, 'ライナー', 'Лайнер', 10165408, '21f513d394d517e47d46386d619efefb7581b291e0e478a348442ba35738106e'), (2, 'オリカ', 'Орика', 10165424, 'fd8cf0cd0e99b5460d02c122e0eef2c5d3981876d834d7da6013cc29261fb210'), (3, 'ミシャ', 'Миша', 10165432, '286cde8d2d17f38da341f2cf86665044ab0b4f451484f300c67b6415b3238ba3'), (4, 'ジャック', 'Джек', 10165440, '0fb89603de785dda7d42ac47393b83396220bc1723fe48be8f1711e6d2c615cd'), (5, 'クルシェ', 'Круше', 10165456, '304ac14908fd411ba09fc6e0de08d7c54fffa52c9c0f591b2beb28ed2641c49e'), (6, 'ラードルフ', 'Радольф', 10165472, '2282cf107d939bbb9627ba593082f8beb43b81b2d824c53f43dcf98439d05d27'), (7, 'アヤタネ', 'Аятанэ', 10165488, '911ba985d68c49af11fb03b5c88f82a30c07a21f7200bb56e9b4d71b7c43bbcb'), (8, 'クレア', 'Клэр', 10165536, 'a217f76849aac60d619478642842309963b57d03d26479814e75fbe7ee6c3c52'), (9, 'シュレリア', 'Шурелия', 10165504, 'c0c9c54e028419859e937232d93e63a3077ddaa32578c3ba8c321931ac14b0cf'), (10, 'レアード', 'Леард', 10165544, 'f03d9c54e51a3fa17aeea8902bdfd588b308367e883c6f12040b5cf5a5adaf85')]
        bindings.append((49, 'レーヴァテイル', 'Рейватель', 0x9b2230,
                         '5b411e88565e880cf070bcbbc0516e75072501ef9eb703d8286beb2693e5fad9'))
        event=next(x for x in entries if x.name=='Event/8.evd')
        with rpk.open('rb') as f:f.seek(event.offset);evd=f.read(event.size)
        self.assertEqual(hashlib.sha256(evd).hexdigest(),
                         '8dc632de65381446e6e5d14a33e04c7e0572481ee7076231596e1716084c5f2f')
        scene=resources.parse_evd(evd).records
        self.assertEqual((scene[13].key,scene[13].metadata[1]),('dialogue/13',49))
        self.assertEqual((scene[10].key,scene[10].metadata[1]),('dialogue/10',6))
        self.assertEqual(struct.unpack_from('<I',elf,0x6f219c-0xff000)[0],0x9b2230)
        actual={}
        fill_source=(ROOT/'native/at1_name_text.cpp').read_text()
        fill_values=[int(v,16) for v in re.findall(r'0x[0-9a-f]+',re.search(r'constexpr std::uint16_t fills\[\]=\{(.*?)\};',fill_source,re.S)[1])]
        self.assertEqual(len(fill_values),len(bindings))
        for row_index,(ident,ja,ru,source,digest) in enumerate(bindings):
            self.assertEqual(cstr(source).decode('cp932'),ja)
            if ident != 49:self.assertEqual(approved[source-0xff000]['ru'],ru)
            off=0x40ff80-0xff000+(ident-1)*20
            sprite=elf[off:off+20]
            slot,x,y,x1,y1,w,h,kind,dx,dy=struct.unpack('<10H',sprite)
            self.assertEqual((w,h,kind,dx,dy),(116,24,0,0,0))
            self.assertEqual((x1+1,y1+1),(x+w,y+h))
            # Actual texture registry, not an assumed atlas number.
            native_id,flags,pathptr=struct.unpack_from('<3I',elf,0x40f4c4-0xff000+(slot-72)*12)
            self.assertEqual(native_id,slot)
            path=cstr(pathptr).decode()
            member=resources.read_fp_index(elf,0x3fe080-0xff000,9,len(fp))[slot-72]
            self.assertEqual(member.name,path+'.lzr')
            if ident == 49:
                self.assertEqual((sprite.hex(),member.name),('4c0086009000f900a70074001800000000000000',
                                                               'res/TIM/chara_name/AT_NAME05.tim.lzr'))
            tim=resources.decompress_lzr(fp[member.offset:member.offset+member.size])
            self.assertEqual(struct.unpack_from('<2I',tim),(16,8))
            palette=struct.unpack_from('<16H',tim,20)
            at=8+struct.unpack_from('<I',tim,8)[0]
            size,tx,ty,width,height=struct.unpack_from('<I4H',tim,at);width*=4
            from collections import Counter
            data=tim[at+12:];rgb=bytearray();hist=Counter();ink_x=set()
            for yy in range(y,y+h):
                for xx in range(x,x+w):
                    index=(data[(yy*width+xx)//2]>>(4*(xx%2)))&15
                    hist[index]+=1;c=palette[index]
                    if c:ink_x.add(xx-x)
                    rgb.extend(((c&31)*255//31,((c>>5)&31)*255//31,((c>>10)&31)*255//31))
            self.assertEqual(hashlib.sha256(rgb).hexdigest(),digest)
            self.assertLessEqual(abs(min(ink_x)+max(ink_x)+1-w),1,
                                 'Japanese ink is centered in the name slot, not in the balloon body')
            # Exact selected crop's modal nontransparent/nonwhite interior.
            # STP is not a colour channel. This binds all fill constants to
            # actual resources, including the nonparallel image IDs 8/9/10.
            fill=max((n,palette[i]&0x7fff) for i,n in hist.items() if i and palette[i]&0x7fff!=0x7fff)[1]
            self.assertEqual(fill_values[row_index],fill)
            actual[ident]={'ja':ja,'ru':ru,'source':f'{source:08X}','sprite_hex':sprite.hex(),
                           'resource':member.name,'tim_sha256':hashlib.sha256(tim).hexdigest(),'crop_rgb_sha256':digest,
                           'outline_rgb':[255,255,255],'fill_rgb555':fill,
                           'fill_rgb':[((fill>>s)&31)*255//31 for s in (0,5,10)]}
        (self.out/'atlas-identities.json').write_text(json.dumps(actual,ensure_ascii=False,indent=2))

    def test_style_one_reserved_ink_stays_on_original_backing(self):
        import artonelico_resources as resources
        import extract_texture_localization as textures
        from PIL import Image

        elf=ELF.read_bytes();self.assertEqual(hashlib.sha256(elf).hexdigest(),
            '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
        rpk=Path(os.environ.get('AT1_RPK',PRIVATE/'retail-files/RPK.BIN'))
        [source]=[asset for asset in textures.inventory(ELF,rpk)
                  if asset['member_name']=='res/TIM/bg/AT_WINDOW1_1.tm2.lzr']
        with rpk.open('rb') as f:
            f.seek(source['offset']);tim=resources.decompress_lzr(f.read(source['size']))
        atlas,_=textures.decode_tm2(tim)
        plate=Image.new('RGBA',(332,183))
        for i in range(1,4):
            va=0x4179f0+48*i-0xff000
            material,x,y,index,kind=struct.unpack_from('<IhhII',elf,va)
            self.assertEqual((index,kind),(0,0))
            texture,u,v,right,bottom=struct.unpack_from('<5H',elf,material-0xff000)
            self.assertEqual(texture,43)
            plate.paste(atlas.crop((u,v,right+1,bottom+1)),(x,y))
        self.assertGreaterEqual(plate.getchannel('A').crop((159,17,296,41)).getextrema()[0],120)
        self.assertLess(plate.getpixel((296,17))[3],120)

    def test_campaign_name_rectangles(self):
        from collections import Counter
        import artonelico_resources as resources

        manifest_path=Path(os.environ.get('AT1_CAMPAIGN_TEXTURE_MANIFEST',
            PRIVATE/'localization/ru-campaign/locale/texture-localization.json'))
        if not manifest_path.is_file():
            self.skipTest('requires the campaign texture manifest for all speaker translations')
        manifest=json.loads(manifest_path.read_text(encoding='utf-8-sig'))
        elf=ELF.read_bytes()
        self.assertEqual(hashlib.sha256(elf).hexdigest(),manifest['elf_sha256'])
        rpk=Path(os.environ.get('AT1_RPK',PRIVATE/'retail-files/RPK.BIN'))
        entries=resources.read_elf_index(elf,rpk.stat().st_size)
        root=next(entry for entry in entries if entry.name=='fpack/chara_name.fp')
        with rpk.open('rb') as f:
            f.seek(root.offset); fp=f.read(root.size)
            used=Counter()
            for entry in entries:
                if not re.fullmatch(r'Event/\d+\.evd',entry.name):continue
                f.seek(entry.offset)
                used.update(record.metadata[1] for record in resources.parse_evd(f.read(entry.size)).records
                            if record.kind=='dialogue')

        sprites={}
        for ident in range(1,166):
            texture,x,y,right,bottom,w,h,kind,dx,dy=struct.unpack_from('<10H',elf,0x310f80+(ident-1)*20)
            self.assertEqual((right+1,bottom+1,w,h,kind,dx,dy),(x+w,y+h,116,24,0,0,0))
            descriptor=(texture,x,y,w,h)
            self.assertNotIn(descriptor,sprites)
            sprites[descriptor]=ident

        expected={}
        atlas=[texture for texture in manifest['textures'] if
               texture['source']['root_name']==root.name]
        assets={texture['source']['member_name']:texture for texture in atlas}
        self.assertEqual(len(assets),9)
        for texture,member in enumerate(resources.read_fp_index(elf,0x3fe080-0xff000,9,len(fp)),72):
            asset=assets[member.name]
            extent=fp[member.offset:member.offset+member.size]
            self.assertEqual(hashlib.sha256(extent).hexdigest(),asset['source']['extent_sha256'])
            tim=resources.decompress_lzr(extent)
            self.assertEqual(hashlib.sha256(tim).hexdigest(),asset['source']['decoded_sha256'])
            self.assertEqual(struct.unpack_from('<2I',tim),(16,8))
            palette=struct.unpack_from('<16H',tim,20)
            at=8+struct.unpack_from('<I',tim,8)[0]
            width=4*struct.unpack_from('<H',tim,at+8)[0]
            for region in asset['text_regions']:
                x,y,w,h=region['rect']
                ident=sprites.pop((texture,x,y,w,h))
                hist=Counter((tim[at+12+(yy*width+xx)//2]>>(4*(xx%2)))&15
                             for yy in range(y,y+h) for xx in range(x,x+w))
                fill=max((count,palette[index]&0x7fff) for index,count in hist.items()
                         if index and palette[index]&0x7fff!=0x7fff)[1]
                expected[ident]=(fill,region['ru'])
        self.assertEqual(set(sprites.values()),{21,60,121})
        self.assertEqual(len(expected),162)
        self.assertEqual(sum(bool(used[ident]) for ident in expected),130)
        self.assertEqual(sum(used[ident] for ident in expected),20264)
        actual={int(ident):(int(fill,16),text) for ident,fill,text in re.findall(
            r'\{(\d+),(0x[0-9a-f]+),U"([^"\n]+)"\}',
            (ROOT/'native/at1_name_text.cpp').read_text(encoding='utf-8'))}
        self.assertEqual(actual,{ident:row for ident,row in expected.items() if ident>10 and ident!=49})


if __name__=='__main__':unittest.main()
