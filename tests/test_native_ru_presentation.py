"""Source-bound RU presentation regressions; actual Windows GDI is optional.
No window, game, GPU, ISO/HD writes, runtime staging, corpus or user-save access.
"""
from __future__ import annotations
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
WORK = Path('/home/xipong/agent-work-main')
PRIVATE = WORK/'builds/ArTonelicoNative/private'
sys.path.insert(0, str(ROOT/'tools'))
import compile_native_text_overlay as comp
import instrument_text_units as instrument
from test_native_text_overlay import native_slices, command, winpath


def balloon_slices(folder, output):
    text = {u: (folder/f'unit_{u}.cpp').read_text() for u in ('000F','0010','000C')}
    def part(u, lo, hi=None):
        start = text[u].index(f'L_{lo:08X}:')
        end = text[u].index(f'L_{hi:08X}:') if hi else text[u].rindex('\n}\n\n}')
        return text[u][start:end]
    def wrap(name, u, body):
        # Same original table entries; never replace native indirect dispatch.
        body = body.replace('unit_000F(c,', 'native_balloon_f(c,').replace('unit_0010(c,', 'native_balloon_10(c,')
        body = body.replace('unit_0004(c,', 'balloon_state(c,').replace('unit_0006(c,', 'capture_frame(c,')
        body = body.replace('unit_0009(c,', 'unknown_anchor(c,').replace('unit_0026(c,', 'screen_parameter(c,')
        body = body.replace('unit_00B5(c,', 'unexpected_shake(c,')
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        # Unselected native boundaries trap at their original position.
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        table = re.search(r'const std::uint16_t entries_'+u+r'\[4096\] = \{.*?\n\};',text[u],re.S)[0]
        table = table.replace('entries_'+u, 'balloon_entries_'+u)
        body = body.replace('entries_'+u, 'balloon_entries_'+u)
        cases = [(i,l) for i,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',text[u]) if l in labels]
        dispatch = ''.join(f'case {i}u:goto {label};\n' for i,label in cases)
        traps = ''.join(f'{l}:throw std::runtime_error("unselected balloon edge {l}");\n' for l in missing)
        return table+f'\nvoid {name}(Cpu &c,unsigned entry,unsigned depth){{\ndispatch_entry:switch(entry){{'+dispatch+f'default:throw std::runtime_error("unselected balloon entry {name}:"+std::to_string(entry)+" pc="+std::to_string(c.pc));}}\n'+body+'\nthrow std::runtime_error("balloon fallthrough");\n'+traps+'}\n'
    prefix = r'''
void native_balloon_f(Cpu&,unsigned,unsigned);
void native_balloon_10(Cpu&,unsigned,unsigned);
void balloon_state(Cpu &c,unsigned e,unsigned){check(e==255,"non-opacity call");c.pc=c.r[31].w[0];}
void unknown_anchor(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected world anchor");}
void unexpected_shake(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected shake");}
void screen_parameter(Cpu &c,unsigned e,unsigned){check(e==12,"screen parameter");c.r[2].sd[0]=0;c.pc=c.r[31].w[0];}
void capture_frame(Cpu &c,unsigned e,unsigned){check(e==77,"frame-list consumer");
    frame.x=std::int32_t(c.r[6].w[0]);frame.y=std::int32_t(c.r[7].w[0]);
    frame.w=ld32(0x4177b0+16);frame.h=ld32(0x4177b0+20);
    frame.tx=std::int32_t(ld32(c.r[19].w[0]));frame.ty=std::int32_t(ld32(c.r[19].w[0]+4));
    for(unsigned i=0;i<5;++i)frame.tail[i]=std::int16_t(ld16(0x4177b0+(i+3)*48+8));c.pc=c.r[31].w[0];}
'''
    code = prefix + wrap('native_balloon_f','000F',part('000F',0x13f704))
    code += wrap('native_balloon_10','0010',part('0010',0x140000,0x14021c)+part('0010',0x140250,0x140278))
    code += 'void native_extent(Cpu &c,unsigned,unsigned){'+part('000C',0x132e54,0x132ebc)+'}\n'
    code += 'void native_draw_advance(Cpu &c){'+part('000C',0x1321b0,0x132218)+'}\n'
    output.write_text(code)


class RuPresentationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage')
        cls.out=Path(os.environ['AGENT_OUT_DIR'])/'ru-presentation'
        cls.out.mkdir()
        cls.elf=PRIVATE/'retail-files/SLPS_256.04'
        cls.baseline=PRIVATE/'generated/retail-2f0a3fe2-port-ipu1'
        cls.transformed=cls.out/'transformed'
        cls.binding=instrument.snapshot(cls.baseline,cls.elf)
        cls.receipt=instrument.instrument(cls.baseline,cls.transformed,cls.elf,cls.binding)
        cls.slices=native_slices(cls.transformed,cls.elf,cls.out/'generated_text_slices.hpp')
        # The original helper used manual metric insertion; the candidate already
        # contains the real producer's hooks. Remove only that helper's duplicate.
        p=cls.out/'generated_text_slices.hpp'
        body=p.read_text()
        body=re.sub(r'    if\(ps2::at1_text::observe\(c,0x(?:1321d4|132cd8)\)\) return;\n','',body)
        p.write_text(body)
        balloon_slices(cls.transformed,cls.out/'generated_balloon_slices.hpp')

    def test_compiler_domain_source_and_legacy_preservation(self):
        font=comp.font_pairs(self.elf.read_bytes())
        src=[{'kind':'text','text':'親父…'}]
        for text in ('…Что это… Что здесь происходит?!','Да… нет','… …','Шурелия'):
            target=[{'kind':'text','text':text}]
            before=copy.deepcopy(target)
            raw=comp.lower(src,target,font,version=3)
            self.assertEqual(target,before)
            self.assertEqual(raw.count(b'\xf0\xa0'),text.count('…'))
            self.assertEqual(comp.layout(raw,13,3)['glyphs'],len(text))
        self.assertEqual(comp.lower(src,[{'kind':'text','text':'…'}],font,3,virtual_ascii=False),b'\x81\x63\0')
        self.assertEqual(comp.lower(src,[{'kind':'text','text':'…'}],font,3,western_ellipsis=False),b'\x81\x63\0')
        for ch in ('親','父','？','！','Ａ','０','\u3000','―'):
            self.assertEqual(comp.lower(src,[{'kind':'text','text':ch}],font,3),ch.encode('cp932')+b'\0')
        self.assertNotIn(b'\xf0\xa0',font)
        with self.assertRaisesRegex(ValueError,'collision'):
            comp.lower(src,[{'kind':'text','text':'…'}],font|{b'\xf0\xa0'},3)
        with self.assertRaisesRegex(ValueError,'reserved'):
            comp.lower(src,[{'kind':'text','text':'\ue05f'}],font,3)

    def build(self,windows=False,fixture='native_ru_presentation_test.cpp'):
        cxx=os.environ.get('WINDOWS_CXX') if windows else str(WORK/'toolchains/clang-18.1.3/bin/clang++')
        exe=self.out/('presentation.exe' if windows else 'presentation')
        path=winpath if windows else str
        include=PRIVATE/'runtime-port/runtime/include'
        args=[cxx,'-std=c++20','-O1','-g0','-ffunction-sections','-fdata-sections','-Wno-unused-label','-Wno-unused-variable','-Wno-deprecated-declarations',
              '-I'+path(ROOT/'native'),'-I'+path(include),'-I'+path(self.baseline),'-I'+path(self.out),'-I'+path(ROOT/'tests'),
              path(ROOT/'tests'/fixture),path(ROOT/'native/at1_font_raster.cpp'),
              path(ROOT/'native/at1_ui_text.cpp'),path(ROOT/'native/at1_name_text.cpp'),path(ROOT/'native/at1_story_controls.cpp'),
              '-Wl,--gc-sections']
        env=dict(os.environ)
        if windows:
            env['TMP']=env['TEMP']=winpath(self.out)
            env['WSLENV']=':'.join(filter(None,[env.get('WSLENV',''),'TMP','TEMP']))
            args+=['-static','-lgdi32','-lbcrypt']
        command(args+['-o',path(exe)],env=env)
        exe.chmod(0o700)
        return exe,env

    def test_transformed_native_long_bottom_side_and_ellipsis(self):
        exe,env=self.build()
        result=command([exe,self.elf],env=env)
        self.assertIn('PASS transformed native',result.stdout)
        (self.out/'native-receipt.json').write_text(json.dumps({'result':result.stdout,'slices':self.slices,'hooks':self.receipt['hooks']},indent=2)+'\n')
        print(result.stdout)

    @unittest.skipUnless(os.environ.get('WINDOWS_CXX'),'WINDOWS_CXX required for actual no-window GDI')
    def test_actual_bundled_gdi_with_native_consumers(self):
        exe,env=self.build(True)
        result=command([exe,winpath(self.elf),winpath(ROOT/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf')],env=env)
        self.assertIn('actual GDI ellipsis advance=20',result.stdout)
        self.assertIn('PASS transformed native',result.stdout)
        (self.out/'windows-receipt.json').write_text(json.dumps({'result':result.stdout,'source_sha256':{str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest() for p in (ROOT/'native/at1_text_overlay.cpp',ROOT/'native/at1_font_raster.cpp',ROOT/'tools/instrument_text_units.py')},'hooks':self.receipt['hooks']},indent=2)+'\n')
        print(result.stdout)


if __name__=='__main__':
    unittest.main(verbosity=2)
