"""Mirrored tail4/6: actual layout + kind3 packet consumer, no window/GS/game.
The image is a geometry diagnostic, NOT retail artwork/full-scene acceptance.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import unittest
import test_native_ru_presentation as presentation

ROOT = presentation.ROOT
# Pinned original auxiliary consumers, not self-certified by a new snapshot.
PINS = {
    '0004': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    '0005': '54a7949da91f9bf48d99fa5b0fcc4754b7656c11ed64c233ce1283999ef01c69',
    '0006': '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934',
}


def mirror_slices(folder, baseline, output):
    for unit, digest in PINS.items():
        assert hashlib.sha256((baseline/f'unit_{unit}.cpp').read_bytes()).hexdigest() == digest
    text = {u: (folder/f'unit_{u}.cpp').read_text() for u in PINS}
    receipts = {}
    def part(u, lo, hi=None):
        t = text[u]
        body = t[t.index(f'L_{lo:08X}:'):t.index(f'L_{hi:08X}:') if hi else t.rindex('\n}\n\n}')]
        receipts[f'{u}:{lo:08x}-{hi or 0:08x}'] = hashlib.sha256(body.encode()).hexdigest()
        # Do not silently concatenate an omitted native fallthrough.
        return body+'\nthrow std::runtime_error("mirror removed fallthrough");\n'
    def wrap(u, body, pre=''):
        body = body.replace('entries_'+u, 'mirror_entries_'+u)
        for v in PINS:
            body = body.replace('unit_'+v+'(c,', 'mirror_'+v+'(c,')
        body = body.replace('unit_0003(c,', 'mirror_texture(c,').replace('unit_0001(c,', 'mirror_flush(c,')
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        table = re.search(r'const std::uint16_t entries_'+u+r'\[4096\] = \{.*?\n\};', text[u], re.S)[0]
        table = table.replace('entries_'+u, 'mirror_entries_'+u)
        cases = [(i,l) for i,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', text[u]) if l in labels]
        dispatch = ''.join(f'case {i}u:goto {l};\n' for i,l in cases)
        traps = ''.join(f'{l}:throw std::runtime_error("mirror unselected edge {l}");\n' for l in sorted(missing))
        return table+f'\nvoid mirror_{u}(Cpu &c,unsigned entry,unsigned depth){{\n{pre}\ndispatch_entry:switch(entry){{{dispatch}default:throw std::runtime_error("mirror unselected {u}:"+std::to_string(entry));}}\n'+body+'\n'+traps+'}\n'
    code = '''
void mirror_0004(Cpu&,unsigned,unsigned);
void mirror_0005(Cpu&,unsigned,unsigned);
void mirror_0006(Cpu&,unsigned,unsigned);
void mirror_texture(Cpu &c,unsigned e,unsigned){
 check(e==92||e==108||e==175,"mirror texture/state boundary");c.pc=c.r[31].w[0];}
void mirror_flush(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected mirror queue flush");}
'''
    code += wrap('0004', part('0004',0x113900,0x11390c)+part('0004',0x113e98))
    # The real list/dispatch reaches kind3. Body/header/name drawing is outside
    # this packet fixture (their native layout still executes in balloon_slices).
    # No mirrored geometry/UV/XYZ producer is replaced.
    pre = '''if(entry==148u && ld16(c.r[5].w[0]+12)!=3){c.pc=c.r[31].w[0];return;}'''
    code += wrap('0005', part('0005',0x11449c,0x1147e8)+part('0005',0x1163b0,0x116420)
                 +part('0005',0x116588,0x116690)+part('0005',0x116710,0x116758)
                 +part('0005',0x1167e4,0x1167fc), pre)
    code += wrap('0006', part('0006',0x118fe4,0x119088))
    output.write_text(code)
    return receipts


def diagnostic(rows, output):
    from PIL import Image, ImageDraw
    # One source-derived before/after pair per mirrored style; no guessed art.
    image = Image.new('RGB',(1304,1000),'#141923')
    d = ImageDraw.Draw(image)
    d.text((12,8),'NATIVE GEOMETRY FIXTURE - NOT GAME / ARTWORK ACCEPTANCE',fill='white')
    for row_index, tail in enumerate((4,6)):
        row = next(r for r in rows if r['tail']==tail and r['name']==17 and r['anchor']==[600,420])
        for col, key in enumerate(('before','after')):
            x0,y0 = 8+col*652,42+row_index*480
            f = row[key]
            d.text((x0,y0),f'tail{tail} {key}: root={f["root"]}, text={f["text"]}',fill='white')
            panel = Image.new('RGB',(640,448),'#222a38')
            p = ImageDraw.Draw(panel)
            p.rectangle((8,8,632,440),outline='#72c48c')
            x,y = f['root']; w,h = f['size']
            p.rectangle((x,y,x+w,y+h),outline='#efca76',width=2)
            p.rectangle((x+5,y+8,x+w-2,y+35),outline='#d68bf0')
            tx,ty = f['text']; tw,th = f['text_size']
            p.rectangle((tx,ty,tx+tw,ty+th),outline='#72bcfc')
            q=f['quad']; p.rectangle((q[0],q[1],q[2],q[3]),outline='#fc8872',width=2)
            image.paste(panel,(x0,y0+20))
    d.text((12,994-20),'green=safe area; gold=body; purple=header; blue=measured text; red=actual kind3 packet quad',fill='white')
    image.save(output)


class MirroredBalloonTests(unittest.TestCase):
    output_name = 'mirrored-balloon'

    @classmethod
    def setUpClass(cls):
        presentation.RuPresentationTests.setUpClass.__func__(cls)
        cls.mirror_receipt=mirror_slices(cls.transformed,cls.baseline,cls.out/'generated_mirror_slices.hpp')
        base=(ROOT/'tests/native_ru_presentation_test.cpp').read_text().split('int main(',1)[0]
        (cls.out/'generated_mirror_base.hpp').write_text(base)
        p=cls.out/'generated_balloon_slices.hpp'
        body=p.read_text()
        body=body.replace('void native_balloon_f(Cpu&,unsigned,unsigned);',
                          'void emit_mirror_frame(Cpu&);\nbool mirror_hook(Cpu&,unsigned);\nvoid native_balloon_f(Cpu&,unsigned,unsigned);',1)
        body=body.replace('ps2::at1_text::observe(c, 0x001401E0u)', 'mirror_hook(c, 0x001401E0u)')
        needle='frame.tail[i]=std::int16_t(ld16(0x4177b0+(i+3)*48+8));c.pc=c.r[31].w[0];'
        assert body.count(needle)==1
        body=body.replace(needle,needle.replace('c.pc=', 'emit_mirror_frame(c);c.pc='))
        p.write_text(body)

    def lane(self, windows):
        exe, env = presentation.RuPresentationTests.build(self,windows,fixture='native_mirrored_balloon_test.cpp')
        lane='windows' if windows else 'native'
        report=self.out/(lane+'-mirrored-rows.json')
        path=presentation.winpath if windows else str
        args=[str(exe),path(self.elf),path(report)]
        if windows:
            args += [path(ROOT/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf')]
        result=subprocess.run(args,text=True,capture_output=True,timeout=60,env=env)
        receipt={'returncode':result.returncode,'stdout':result.stdout,'stderr':result.stderr,
                 'elf_sha256':hashlib.sha256(self.elf.read_bytes()).hexdigest(),
                 'source_sha256':{str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest() for p in
                    (ROOT/'native/at1_text_overlay.cpp',ROOT/'native/at1_font_raster.cpp',ROOT/'tools/instrument_text_units.py',
                     ROOT/'tests/native_mirrored_balloon_test.cpp',Path(__file__))},
                 'auxiliary_original_pins':PINS,'mirror_slices':self.mirror_receipt,'hooks':self.receipt['hooks']}
        (self.out/(lane+'-mirrored-receipt.json')).write_text(json.dumps(receipt,indent=2)+'\n')
        print(result.stdout+result.stderr)
        if report.is_file():
            try:
                rows=json.loads(report.read_text())
            except json.JSONDecodeError:
                rows=[]  # A trapped native edge can leave an incomplete report.
            if rows:
                diagnostic(rows,self.out/(lane+'-mirrored-geometry.png'))
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        self.assertIn('PASS mirrored native',result.stdout)

    def test_native_mirrored_root_and_packet(self):
        self.lane(False)

    @unittest.skipUnless(os.environ.get('WINDOWS_CXX'),'WINDOWS_CXX required for actual no-window GDI')
    def test_windows_gdi_mirrored_root_and_packet(self):
        self.lane(True)


if __name__=='__main__':
    unittest.main(verbosity=2)
