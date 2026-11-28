"""Real named-image producer -> list/type15 -> UI/native glyph packets; no game.

Uses private actual ELF/AOT. Unknown branches and removed fallthroughs trap.
The heap publication, resident cache and font advances are controlled boundaries,
not proof of Windows GDI, a real allocator invocation, texture upload or GS.
"""
from __future__ import annotations
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import unittest

ROOT=Path(__file__).resolve().parents[1]
PRIVATE=Path('/home/xipong/agent-work-main/builds/ArTonelicoNative/private')
ELF=PRIVATE/'retail-files/SLPS_256.04'
GENERATED=PRIVATE/'generated/retail-2f0a3fe2-text-ascii'
RUNTIME=ROOT/'upstream/runtime/runtime/include'
RUNTIME_SRC=RUNTIME.parent/'src'
sys.path.insert(0,str(ROOT/'tools'))
import instrument_name_text_units as ins
import instrument_ui_text_units as ui_ins

import compile_native_ui_text as ui_compile


def command(args):
    p=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=180)
    if p.returncode:raise AssertionError(f'{args}\n{p.returncode}\n{p.stdout}\n{p.stderr}')
    return p


def name_transport_source():
    from rendering.presentation.test_gpu_present_ack import scope
    from test_native_packet_transport import production_transport_source

    # Reuse the real GIF parser/DMA delivery projection, replacing its deque
    # with the actual ring. The shared GS write observer remains a CPU fixture.
    source=production_transport_source().split('namespace {\nunsigned checks=',1)[0]
    source=source.replace('alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};', '')
    source=source.replace('bool g_watch_on=false;', '')
    queue=scope(source,'namespace queue {')
    source=source.replace(queue,'',1)
    source=source.replace('frame{},test{},alpha{},zbuf{};',
                          'frame{},test{},alpha{},zbuf{},xyoffset{},scissor{};')
    source=source.replace('int count=0;', 'int count=0; unsigned scanmsk=0;')
    gs=(RUNTIME_SRC/'gs/gs.cpp').read_text()
    system=(RUNTIME_SRC/'system.cpp').read_text()
    request=gs[gs.index('enum class TitleOp'):gs.index('std::uint64_t g_native_ui_accepted')]
    vu_arm=system.split('            case gs::queue::kNativeUi:\n',1)[1].split('                break;\n',1)[0]
    render_arm=scope(gs,'case queue::kNativeUi: {').split('{',1)[1].rsplit('break;',1)[0]
    native=scope(gs,'bool render_native_ui(')+'\n'+scope(gs,'bool submit_native_ui(')
    fixture=(ROOT/'tests/native_name_transport_test.cpp').read_text()
    return ('#include "gs/queue.hpp"\n'+source+fixture.replace('/* ACTUAL_REQUEST */',request)
            .replace('/* ACTUAL_NATIVE */',native).replace('/* ACTUAL_VU_UI */',vu_arm)
            .replace('/* ACTUAL_GS_UI */',render_arm))


def slices(folder,output):
    spans={
        '0001':[(0x10694c,0x106a0c)],
        '0003':[(0x10e5ec,0x10e79c),(0x10ecbc,0x10ed04)],
        '0005':[(0x1147e8,0x114a90),(0x114ccc,0x114f44),(0x1158f0,0x115948),
                (0x1163b0,0x116420),(0x116510,0x116690),(0x11700c,0x11724c),
                (0x117638,0x117648),(0x117d6c,0x117dec),(0x117e5c,0x117e70)],
        '0006':[(0x118b58,0x118b98),(0x118fe4,0x119088)],
        '0007':[(0x11e0ec,0x11e2dc),(0x11fbf0,0x11fc64),(0x11fdd0,0x11ff10)],
        '0008':[(0x120cec,0x120f24),(0x123b90,0x123f40)],
        '000C':[(0x130adc,0x131a8c),(0x131a8c,0x132e54),(0x132fec,0x133ad0)],
        '000F':[(0x13f7bc,0x13f9e4),(0x13fea0,None)],
        '0010':[(0x140004,0x140064),(0x140184,0x14021c)],
    }
    text={u:(folder/f'unit_{u}.cpp').read_text() for u in spans}
    from instrument_texture_label_units import instrument_flush
    text['0001']=instrument_flush(text['0001'])
    # The System-only observers do not own any slot/record used by this fixture.
    # Remove exactly their validated insertions, preserving every name hook.
    text['0005']=ui_ins.native_list_original(text['0005'])
    code=['#include "units.hpp"\n#include "at1_name_text.hpp"\n#include "at1_ui_text.hpp"\n#include "at1_input_prompts.hpp"\n#include "at1_native_packets.hpp"\n#include "at1_text_layout.hpp"\n#include <stdexcept>\n']
    image=ui_ins.PROFILE.validate(ELF.read_bytes())
    code.append(ui_ins.menu_draw_prefix(ui_ins.PROFILE,image,ui_ins.system_widget_binding(ui_ins.PROFILE,image)))
    code.append('extern void capture_name_entry(ps2::Cpu&);\nextern void capture_name_pass(ps2::Cpu&);\nextern void capture_name_font(ps2::Cpu&);\nextern bool stop_name_font_upload;\nnamespace gen {using namespace ps2;\nbool fixture_name_flush(Cpu &,unsigned);\nvoid fixture_name_dma_call(Cpu &,unsigned);\n')
    refs=set();receipt={}
    for u,ranges in spans.items():
        body=''
        for lo,hi in ranges:
            t=text[u];raw=t[t.index(f'L_{lo:08X}:'):t.index(f'L_{hi:08X}:')] if hi else t[t.index(f'L_{lo:08X}:'):t.rfind('\n}\n\n}\n')]
            receipt[f'{u}:{lo:08X}-{hi or 0:08X}']=hashlib.sha256(raw.encode()).hexdigest()
            if lo==0x10694c:
                raw=raw.replace('L_0010694C:\n','L_0010694C:\n    if (fixture_name_flush(c,entry)) return;\n',1)
            if lo==0x11fdd0:
                call=next(l for l in raw.splitlines() if 'unit_0008(c, 71u' in l)
                raw=raw[:raw.index(call)+len(call)]
            # These read-only pointer-transport callbacks are unrelated external
            # boundaries, not geometry/render replacements. Original operations
            # and all name/UI hooks remain in their actual positions.
            raw=re.sub(r'^    ps2::at1_desktop_pointer::session\(\)\.(?:before_draw|after_draw|recipe_observe)\(.*?;\n','',raw,flags=re.M)
            raw=raw.replace('L_00131440:\n','L_00131440:\n    capture_name_font(c);\n',1)
            raw=raw.replace('L_00131990:\n','L_00131990:\n    if(stop_name_font_upload)throw std::runtime_error("EXPECTED name font upload boundary");\n',1)
            raw=raw.replace('L_00117640:\n','L_00117640:\n    capture_name_pass(c);\n',1)
            if lo==0x116510:
                raw=raw.replace('L_00116588:\n','L_00116588:\n    capture_name_entry(c);\n',1)
            body+=raw+'\nthrow std::runtime_error("removed fallthrough '+u+':'+f'{lo:08X}'+'");\n'
        labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
        cases=[(n,l) for n,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',text[u]) if l in labels]
        table=re.search(r'const std::uint16_t entries_'+u+r'\[4096\] = \{.*?\n\};',text[u],re.S)[0]
        default=''
        if u=='0003':default='if(entry==92 || entry==108 || entry==175){c.pc=c.r[31].w[0];return;}'
        code += [table,f'\nvoid unit_{u}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry:\nswitch(entry){{',
                 ''.join(f'case {n}u:goto {l};' for n,l in cases),'default:'+default+'throw std::runtime_error("unselected entry '+u+' "+std::to_string(entry));}\n',
                 body,''.join(f'{l}:throw std::runtime_error("unselected edge {l}");\n' for l in sorted(missing)),'}\n']
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,',body))
    for u in refs-spans.keys():
        if u=='008F':code += ['void unit_008F(Cpu &c,std::uint32_t e,std::uint32_t){fixture_name_dma_call(c,e);}\n']
        elif u=='008B':code += ['void unit_008B(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=123||c.r[31].w[0]!=0x106994)throw std::runtime_error("unexpected GS sync boundary");c.pc=c.r[31].w[0];}\n']
        elif u=='0004':code += ['void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=255&&e!=290)throw std::runtime_error("unselected texture/opacity");c.pc=c.r[31].w[0];}\n']
        else:code += [f'void unit_{u}(Cpu&,std::uint32_t,std::uint32_t){{throw std::runtime_error("unexecuted callee {u}");}}\n']
    code+=['}\nnamespace ps2 {void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){switch(c.pc&~0x3fffu){\n']
    for u,t in text.items():
        base=int(re.search(r'^L_([0-9A-F]+):',t,re.M)[1],16)&~0x3fff
        code += [f'case 0x{base:x}:gen::unit_{u}(c,gen::entries_{u}[(c.pc-0x{base:x})>>2],depth);return;\n']
    code+=['default:throw std::runtime_error("unexecuted dispatch "+std::to_string(c.pc));}}}\n']
    output.write_text(''.join(code));return receipt


class NameTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out=Path(os.environ['AGENT_OUT_DIR'])/'native-name-text';cls.out.mkdir()
        for n in ('cpu-result.txt','source-receipt.json','instrumentation-receipt.json','atlas-identities.json'):(cls.out/n).write_text('NOT EXECUTED\n')

    def reviewed_ui_stage(self):
        stage=self.out/'name-predecessor'
        if not stage.exists():
            ui_ins.instrument(GENERATED,stage,ELF,ui_ins.snapshot(GENERATED,ELF))
        return stage

    def test_actual_atlas_identities(self):
        import artonelico_resources as resources
        elf=ELF.read_bytes()
        rpk=PRIVATE/'retail-files/RPK.BIN'
        entries=resources.read_elf_index(elf,rpk.stat().st_size)
        fp_entry=next(x for x in entries if x.name=='fpack/chara_name.fp')
        with rpk.open('rb') as f:f.seek(fp_entry.offset);fp=f.read(fp_entry.size)
        catalog=json.loads((PRIVATE/'localization/ru-opening/delivery/basic-ui-ru.source-bound.json').read_text())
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

    def test_source_bound_instrumenter(self):
        generated=self.reviewed_ui_stage()
        binding=ins.snapshot(generated,ELF);staged=self.out/'staged'
        receipt=ins.instrument(generated,staged,ELF,binding)
        self.assertEqual(receipt['hooks'],{'00116588':'unit_0005.cpp','00117640':'unit_0005.cpp'})
        self.assertEqual(receipt['native_name_ids'],[*range(1,11),49])
        for n,h in binding['files'].items():
            current=(staged/n).read_bytes()
            if n=='unit_0005.cpp':
                current=ins.consumer_original(current.decode()).encode()
            self.assertEqual(hashlib.sha256(current).hexdigest(),h)
        composed={n:(staged/n).read_text() for n in ('unit_0005.cpp','unit_0006.cpp')}
        label_ins=importlib.import_module('instrument_texture_label_units')
        label_ins.validate_complete_consumers(composed,ELF.read_bytes())
        with self.assertRaisesRegex(ValueError,'canonical complete name producer'):
            label_ins.validate_complete_consumers({**composed,'unit_0005.cpp':composed['unit_0005.cpp'].replace(
                'if (native == 2) return;', 'if (native == 2) goto L_001163F4;',1)},ELF.read_bytes())
        with self.assertRaisesRegex(ValueError,'existing'):ins.instrument(generated,staged,ELF,binding)
        with self.assertRaisesRegex(ValueError,'already'):ins.snapshot(staged,ELF)
        bad=dict(binding);bad['elf_sha256']='0'*64
        with self.assertRaisesRegex(ValueError,'binding drift'):ins.instrument(generated,self.out/'bad',ELF,bad)
        # No new complete-unit allowlist: both edits must still invert to the
        # SAME reviewed original source. A merely rehashed unknown unit refuses.
        unknown=self.out/'unknown';unknown.mkdir()
        for n in binding['files']:
            (unknown/n).write_bytes((generated/n).read_bytes())
        p=unknown/'unit_0005.cpp';p.write_text(p.read_text().replace('L_00117640:\n','L_00117640:\n    // unknown continuation\n',1))
        with self.assertRaisesRegex(ValueError,'unreviewed'):ins.snapshot(unknown,ELF)
        command(['clang++','-std=c++20','-fsyntax-only','-w','-I',ROOT/'native','-I',RUNTIME,staged/'unit_0005.cpp'])
        (self.out/'instrumentation-receipt.json').write_text(json.dumps(receipt,indent=2))

    def test_actual_named_native_consumers(self):
        generated=self.reviewed_ui_stage()
        staged=self.out/'native-staged';ins.instrument(generated,staged,ELF,ins.snapshot(generated,ELF))
        source=self.out/'name-slices.cpp';receipt=slices(staged,source)
        transport=self.out/'name-transport.cpp';transport.write_text(name_transport_source())
        exe=self.out/'name-cpu'
        command(['clang++','-std=c++20','-O1','-w','-ffunction-sections','-fdata-sections',
                 '-DUI_TEST_CORE_HAS_SHARED_HEAP','-DPS2_GPU','-I',ROOT/'native','-I',RUNTIME,'-I',RUNTIME_SRC,'-I',staged,
                 ROOT/'tests/native_name_text_test.cpp',ROOT/'native/at1_font_raster.cpp',ROOT/'native/at1_story_controls.cpp',
                 ROOT/'native/at1_input_prompts.cpp',source,transport,RUNTIME_SRC/'gs/queue.cpp',
                 '-pthread','-Wl,--gc-sections','-o',exe])
        canonical=ROOT/'localization/ru-opening/basic-ui.at1ui'
        extended=canonical.read_bytes()
        self.assertEqual(hashlib.sha256(extended).hexdigest(),
                         '0c63d4fcd3976a06fdccbe827e4576c78cf15e863c00c03312b3d9c03b26ab8c')
        self.assertEqual(struct.unpack_from('<I',extended,40)[0],264)
        ja='レーヴァテイル'.encode('cp932')+b'\0'; ru='Рейватель'.encode('cp932')+b'\0'
        row=struct.pack('<4I',0x8b3230,len(ja),len(ru),0)+ja+ru
        self.assertTrue(extended.endswith(row))
        # The original workbook has neither the Viola caption nor later UI polish.
        catalog=ui_compile.load_json(PRIVATE/'localization/ru-opening/delivery/basic-ui-ru.source-bound.json')
        payload,_=ui_compile.compile_package(ELF.read_bytes(),catalog)
        self.assertEqual(hashlib.sha256(payload).hexdigest(),
                         'ae26b10c8e7a14a1ed1d0455a112f19d50d963eb3a4efe80d5932febf6b9a43e')
        legacy=self.out/'without-id49.at1ui';legacy.write_bytes(payload)
        baseline=command([exe,ELF,legacy]);print(baseline.stdout)
        result=command([exe,ELF,canonical,'viola']);self.assertIn('PASS Viola speaker image 49',result.stdout)
        self.assertIn('PASS speaker transport',result.stdout)
        print(result.stdout)
        if full_ui:=os.environ.get('AT1_CAMPAIGN_UI'):
            checked=command([exe,ELF,full_ui,'campaign']);print(checked.stdout)
        # A legal custom UI subset and fixed-grid mode predate name rendering.
        # The optional header consumer must neither demand all ten translations
        # nor turn those supported UI modes into startup failures.
        count,=struct.unpack_from('<I',payload,40);at=44;rows=[]
        for _ in range(count):
            off,ns,nt,flags=struct.unpack_from('<4I',payload,at);at+=16
            original=payload[at:at+ns];target=payload[at+ns:at+ns+nt];at+=ns+nt
            rows.append((off,original,target,flags))
        self.assertEqual(at,len(payload))
        lyner=next(r for r in rows if r[0]==0x9b1ca0-0xff000)
        unrelated=next(r for r in rows if r[0]!=lyner[0])
        for mode,selection in [('none',[unrelated]),('subset',[lyner]),
                               ('unchanged',[(lyner[0],lyner[1],lyner[1],lyner[3])]),('fixed',rows),('disabled',rows)]:
            data=payload[:40]+struct.pack('<I',len(selection))
            for off,original,target,flags in selection:
                data+=struct.pack('<4I',off,len(original),len(target),flags)+original+target
            package=self.out/(mode+'.at1ui');package.write_bytes(data)
            checked=command([exe,ELF,package,mode]);print(checked.stdout)
        (self.out/'cpu-result.txt').write_text(baseline.stdout+result.stdout+result.stderr)
        (self.out/'source-receipt.json').write_text(json.dumps(receipt,indent=2))

if __name__=='__main__':unittest.main()
