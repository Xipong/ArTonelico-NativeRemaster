"""Focused presentation-only checks; no game launch or runtime/CMake writes.
Use agent-storage. WINDOWS_CXX enables the authorized actual no-window GDI test.
"""
from __future__ import annotations
import copy
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import unittest
import zlib

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = PROJECT / 'upstream/runtime/runtime'
WORKSPACE = Path('/home/xipong/agent-work-main')
sys.path.insert(0, str(PROJECT / 'tools'))
import artonelico_resources as ar
import compile_native_text_overlay as comp
import export_native_text_edits as editor
import instrument_text_units as ins
PRIVATE = WORKSPACE / 'builds/ArTonelicoNative/private'
WCXX = os.environ.get('WINDOWS_CXX', '')


def command(args, **kwargs):
    r = subprocess.run([str(a) for a in args], text=True, capture_output=True, timeout=240, **kwargs)
    if r.returncode:
        raise AssertionError(f'exit={r.returncode} {args}\n{r.stdout}\n{r.stderr}')
    return r


def winpath(p):
    return command(['wslpath', '-w', str(Path(p).resolve())]).stdout.strip()


def native_slices(folder, elf, output, *, instrumented=False):
    """AOT label bodies; unknown edges trap, never emulate heap/layout."""
    ranges = {
        '0000': [(0x100388, 0x1003a4)],
        '00B5': [(0x3d4ec8, 0x3d50b8), (0x3d5350, 0x3d5a38),
                 (0x3d5c40, 0x3d5cf0), (0x3d7064, 0x3d71a0), (0x3d7350, 0x3d7508)],
        '0090': [(0x343bb0, 0x343bc0)],
        '0093': [(0x34c108, 0x34c170)],
        '000C': [(0x130adc,0x130b94),(0x1320dc,0x13233c),(0x132510,0x1325d0),
                 (0x1326a0,0x1327f4),(0x132af0,0x132e54),(0x132fec,0x133ad0)],
    }
    parts = ['#include "units.hpp"\nnamespace gen {\nusing namespace ps2;\n']
    refs = set()
    receipt = {}
    for unit, spans in ranges.items():
        name = 'unit_'+unit
        text = (folder/(name+'.cpp')).read_text()
        if not instrumented and 'at1_text::observe' in text:
            raise ValueError('text slice fixture needs raw AOT, not an already hooked player unit')
        body = ''
        for lo, hi in spans:
            start, end = text.index(f'L_{lo:08X}:'), text.index(f'L_{hi:08X}:')
            part = text[start:end]
            receipt[f'{unit}:{lo:08x}-{hi:08x}'] = hashlib.sha256(part.encode()).hexdigest()
            for pc in (0x1321d4,0x132cd8):
                label = f'L_{pc:08X}:\n'
                if label in part:
                    if instrumented:
                        assert part.count(label+f'    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n') == 1
                    else:
                        part = part.replace(label,label+f'    if(ps2::at1_text::observe(c,0x{pc:x})) return;\n')
            body += part
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        table = re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};', text, re.S)[0]
        cases = [(i,l) for i,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', text) if l in labels]
        switch = ''.join(f'case {i}u: goto {l};\n' for i,l in cases)
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,', body))
        parts += [table, f'\nvoid {name}(Cpu &c,std::uint32_t entry,std::uint32_t depth) {{\ndispatch_entry:\nswitch(entry){{\n',
                  switch, 'default: throw std::runtime_error("unexecuted native slice boundary");\n}\n', body, '}\n']
    for unit in refs - ranges.keys():
        parts.append(f'void unit_{unit}(Cpu &,std::uint32_t,std::uint32_t){{throw std::runtime_error("unexecuted external native slice {unit}");}}\n')
    parts.append('}\nvoid sliced_dispatch(ps2::Cpu &c,std::uint32_t depth){switch(c.pc & ~0x3fffu){\n')
    for unit in ranges:
        text = (folder/('unit_'+unit+'.cpp')).read_text()
        label = int(re.search(r'^L_([0-9A-F]+):', text,re.M)[1],16) & ~0x3fff
        parts.append(f'case 0x{label:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{label:x})>>2],depth);return;\n')
    parts.append('default: throw std::runtime_error("unexecuted sliced PC");}}\nvoid init_native_tables(){\n')
    data = elf.read_bytes()
    def word(pc): return struct.unpack_from('<I',data,pc-0xff000)[0]
    spans = [(0x58ddb0,64),(0x58df00,200),(0x985978,100)]
    spans += [(word(0x58ddb0+4*i),20) for i in range(15)]
    spans += [(word(0x58df04+8*i),20) for i in range(25)]
    for pc, n in spans:
        raw = data[pc-0xff000:pc-0xff000+n]
        if len(raw)!=n: raise ValueError('table slice bound')
        parts.append('{'+'const unsigned char b[]={'+','.join(map(str,raw))+'};std::memcpy(ps2::g_ram+0x%x,b,sizeof b);}'%pc)
    parts.append('}\n')
    output.write_text(''.join(parts))
    return receipt


# The probe reuses the existing controlled Cpu/RAM fixture and production code.
# It is emitted only into AGENT_OUT_DIR; canonical C++ fixtures stay unchanged.
VIRTUAL_PROBE = r'''
#define main original_overlay_contract_main
#include "@FIXTURE@"
#undef main
int main(int argc,char **argv){try{
    check(argc>=4,"MODE ELF EVD or gdi ELF PACKAGE RPK OUT TTF FACE WEIGHT EM BASELINE");
    if(std::string(argv[1])=="numero-gdi") {
        check(argc==7,"numero-gdi TTF FACE WEIGHT EM BASELINE");
        NativeFontConfig font{std::filesystem::u8path(argv[2]),argv[3],std::stoi(argv[4]),std::stoi(argv[5]),std::stoi(argv[6])};
        Tile tile;NativeGlyphMetrics metric;std::string why;
        for(bool proportional:{false,true}) {
            font.proportional=proportional;
            const bool ready=rasterize_translated_glyph(U'№',font,tile,why,&metric);
            check(ready,why.c_str());
            check(std::any_of(tile.begin(),tile.end(),[](auto b){return b;}) && metric.advance>0 && metric.advance<=24,
                  "actual numero outline/advance");
        }
        std::cout<<"numero GDI fixed/proportional PASS\n";return 0;
    }
    const bool gdi=std::string(argv[1])=="gdi";
    if(gdi){
        check(argc==11,"gdi args");std::string why;
        NativeFontConfig font{std::filesystem::u8path(argv[6]),argv[7],std::stoi(argv[8]),std::stoi(argv[9]),std::stoi(argv[10])};font.proportional=true;
        check(configure(std::filesystem::u8path(argv[3]),std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[4]),Mode::present,font,why),why.c_str());
        std::ofstream tiles(std::filesystem::u8path(argv[5])/"ascii-95.tiles",std::ios::binary);
        std::ofstream owned(std::filesystem::u8path(argv[5])/"owned.tiles",std::ios::binary);
        for(auto &tile:config.tiles)owned.write(reinterpret_cast<const char*>(tile.data()),tile.size());
        std::cout<<"{\"glyphs\":[";
        for(unsigned i=0;i<95;++i){
            Tile tile;NativeGlyphMetrics metric;const auto ch=char32_t(32+i);
            check(rasterize_translated_glyph(ch,font,tile,why,&metric),why.c_str());
            check(tile==config.tiles[66+i]&&metric.advance==config.metrics[66+i].advance&&metric.ink_right==config.metrics[66+i].ink_right,"cache metrics/raster drift");
            check(metric.advance>0&&metric.advance<=24&&metric.ink_right>=0&&metric.ink_right<=24,"metric bound");
            const bool ink=std::any_of(tile.begin(),tile.end(),[](auto b){return b!=0;});
            check(ink==(i!=0),"only ASCII space may be blank");
            tiles.write(reinterpret_cast<const char*>(tile.data()),tile.size());
            std::cout<<(i?",":"")<<"{\"scalar\":"<<unsigned(ch)<<",\"pair\":"<<translated_ascii_cp932(ch)<<",\"advance\":"<<metric.advance<<",\"ink_right\":"<<metric.ink_right<<"}";
        }
        Tile tile;check(!rasterize_translated_glyph(0xe000,font,tile,why),"PUA is not a font scalar");
        check(!rasterize_translated_glyph(0xff1f,font,tile,why),"fullwidth font takeover");
        std::cout<<"],\"all95\":true}\n";
    }else{
        auto elf=read_file(std::filesystem::u8path(argv[2]),16<<20);config.font=Bytes(elf.begin()+0x545ef0,elf.begin()+0x545ef0+4558);
        Target t;t.event=1;t.ordinal=28;t.offset=2100;t.source_length=11;
        for(unsigned i=0;i<95;++i){auto pair=translated_ascii_cp932(char32_t(32+i));t.replacement.push_back(pair>>8);t.replacement.push_back(pair);}
        t.replacement.push_back(0);load_fixture_source(t,argv[3]);validate_target(t,config.font);check(t.virtual_ascii,"new target not recognized");
        config.targets.push_back(t);config.blob=t.replacement;config.blob.resize((config.blob.size()+31)&~15u);config.mode=Mode::present;config.proportional=true;config.virtual_ascii=true;
        for(int i=0;i<kGlyphCount;++i){config.metrics[i]={10,10};config.tiles[i].fill(std::uint8_t(i+1));}
        config.tiles[66].fill(0);config.metrics[66]={5,0};config.blank={5,0};
        for(auto pair:{0xf07fu,0xf0a2u,0xf13fu,0xfcfcu}){auto bad=t;bad.replacement={std::uint8_t(pair>>8),std::uint8_t(pair),0};bool refused=false;
            try{validate_target(bad,config.font);}catch(...){refused=true;}check(refused,"unknown target code admitted");}
        auto font=config.font;font.insert(font.end(),{0xf0,0x40});bool refused=false;try{validate_target(t,font);}catch(...){refused=true;}check(refused,"native font collision admitted");
        font=config.font;font.insert(font.end(),{0xf0,0xa1});refused=false;try{validate_target(t,font);}catch(...){refused=true;}check(refused,"native numero collision admitted");
    }
    for(unsigned i=0;i<95;++i){const auto pair=translated_ascii_cp932(char32_t(32+i));check(ascii_index(pair)==int(i)&&glyph_index(pair)==int(66+i),"mapping mismatch");}
    check(!translated_ascii_cp932(31)&&!translated_ascii_cp932(127)&&ascii_index(0xf07f)<0&&ascii_index(0xf0a0)<0,"mapping bounds");
    check(translated_glyph_cp932(U'№')==0xf0a1&&translated_glyph_scalar(0xf0a1)==U'№'&&!translated_glyph_scalar(0xf0a2),"exact numero code");
    // Production planner: virtual punctuation, old fullwidth punctuation and U3000
    // coexist. New virtual space alone gets the narrow GDI blank advance.
    constexpr unsigned text=0xc3fbd8;bind_guest();st16(text+22,352);st16(text+24,352);st16(text+28,16);st16(text+174,100);st16(text+176,100);st8(text+30,13);
    if(gdi){auto smoke=plan_layout(target(),text);unsigned width=0;std::cout<<"{\"smoke_advances_fixed\":[";
        for(std::size_t i=0;i<smoke.advances.size();++i){width+=smoke.advances[i];std::cout<<(i?",":"")<<smoke.advances[i];}
        std::cout<<"],\"smoke_width_fixed\":"<<width<<",\"D\":352,\"pen_inset_texels\":1}\n";}
    Target mixed=target();auto q=translated_ascii_cp932(U'?'),sp=translated_ascii_cp932(U' ');
    mixed.replacement={0x84,0x50,std::uint8_t(q>>8),std::uint8_t(q),std::uint8_t(sp>>8),std::uint8_t(sp),0x81,0x48,0x81,0x40,0};validate_target(mixed,config.font);
    auto plan=plan_layout(mixed,text);check(plan.advances.size()==5,"mixed glyph count");
    check(plan.advances[1]==unsigned(config.metrics[66+int(U'?'-32)].advance*352/24)&&plan.advances[2]==unsigned(config.metrics[66].advance*352/24),"virtual planner metrics");
    check(plan.advances[3]==352&&plan.advances[4]==352,"new mixed target narrowed original fullwidth glyph");
    auto legacy=mixed;legacy.replacement={0x84,0x50,0x81,0x48,0x81,0x40,0};validate_target(legacy,config.font);check(!legacy.virtual_ascii,"legacy detection");
    check(plan_layout(legacy,text).advances.back()==unsigned(config.blank.advance*352/24),"old V2 space compatibility");
    // Small native width: real virtual blank splits words before the second word.
    auto words=mixed;words.replacement={0xf0,0x61,0xf0,0x40,0xf0,0x61,0};validate_target(words,config.font);st8(text+30,1);
    auto wrapped=plan_layout(words,text);check(std::search(wrapped.layout.begin(),wrapped.layout.end(),std::begin("CR"),std::end("CR")-1)!=wrapped.layout.end(),"virtual blank did not word-wrap");st8(text+30,13);
    // Five live slots, one reused generation, both advance seams.
    target().replacement=mixed.replacement;target().virtual_ascii=true;
    proportional_contracts(gdi);
    auto retained=Bytes(g_ram+slots[0].pointer,g_ram+slots[0].pointer+5*kLayoutStride);
    Cpu c{};constexpr unsigned input=0x170000;
    for(unsigned i=0;i<95;++i){
        auto pair=translated_ascii_cp932(char32_t(32+i));st8(input,pair>>8);st8(input+1,pair);
        for(unsigned cache:{0u,20u,21u,209u}){
            baseline(c);c.r[4].w[0]=input;c.r[5].w[0]=cache;auto saved=c;
            std::fill(g_ram+kCache,g_ram+kCache+0x100+240*256,0xcc);st8(kDirty,0);
            check(observe(c,0x131440),"virtual glyph leaf not handled");auto dst=kCache+0x100+(cache/21)*24*256+(cache%21)*12;
            for(unsigned y=0;y<24;++y)for(unsigned x=0;x<12;++x)check(ld8(dst+y*256+x)==config.tiles[66+i][y*12+x],"virtual cache tile mismatch");
            check(ld8(dst-1)==0xcc&&ld8(dst+12)==0xcc&&ld8(kDirty)==1,"cache neighbor/dirty drift");saved.pc=saved.r[31].w[0];saved.budget-=2601;check(!std::memcmp(&saved,&c,sizeof c),"virtual leaf ABI");
        }
    }
    // All actual original FontList pairs fall through with identical Cpu and cache.
    Bytes cache_before(g_ram+kCache,g_ram+kCache+0x100+240*256);auto dirty=ld8(kDirty);
    for(std::size_t i=0;i<config.font.size();i+=2){st8(input,config.font[i]);st8(input+1,config.font[i+1]);baseline(c);c.r[4].w[0]=input;auto before=c;
        check(!observe(c,0x131440)&&!std::memcmp(&before,&c,sizeof c),"original bank intercepted");}
    check(std::equal(cache_before.begin(),cache_before.end(),g_ram+kCache)&&ld8(kDirty)==dirty,"original cache changed");
    check(std::equal(retained.begin(),retained.end(),g_ram+slots[0].pointer),"glyph loads rewrote five layout slices");
    // Unknown bank/code and wrong leaf ABI remain inert.
    st8(input,0xf0);st8(input+1,0xa2);nochange(c,0x131440);st8(input+1,0x41);c.r[6].w[0]=1;nochange(c,0x131440);c.r[6].w[0]=0;c.r[31].w[0]=0;nochange(c,0x131440);
    std::cout<<"virtual95 mapping/planner/cache/ABI + original2279 unchanged + five slots PASS; real_gdi="<<gdi<<"\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
'''


VIRTUAL_NATIVE_PROBE = r'''
#define main original_kernel_contract_main
#include "@FIXTURE@"
#undef main
int main(){try{
    using namespace ps2::at1_text;
    setup();dispatch_mode=0;init_native_tables();config.targets.emplace_back();config.proportional=true;
    constexpr unsigned text=0xc3fbd8,str=0xe10000;Cpu c{};c.r[28].sd[0]=0xa7ea70;
    for(auto &m:config.metrics)m={10,11};config.metrics[66]={5,0};config.blank={5,0};
    Target t;t.virtual_ascii=true;for(unsigned i=0;i<95;++i){auto p=translated_ascii_cp932(char32_t(32+i));t.replacement.insert(t.replacement.end(),{std::uint8_t(p>>8),std::uint8_t(p)});}t.replacement.push_back(0);
    std::memset(g_ram+text,0,180);st8(text+30,186);st16(text+22,352);st16(text+24,352);st16(text+28,16);st16(text+174,100);st16(text+176,100);
    auto plan=plan_layout(t,text);unsigned width=0;for(auto a:plan.advances)width+=a;plan.pointer=str;plan.generation=1;slots[0]=plan;
    std::copy(plan.layout.begin(),plan.layout.end(),g_ram+str);st32(text,str);st8(text+30,255);st16(text-64,1);
    c.r[4].sd[0]=text;invoke(c,0x132af0);check(ld16(text+170)==width&&ld16(text+48)==1,"actual native virtual95 measure/plan disagreement");
    c.r[4].sd[0]=str;invoke(c,0x1326a0);check(c.r[2].w[0]==95,"actual native virtual95 classifier/count");
    c.r[4].sd[0]=text;invoke(c,0x132510);check(ld8(text+31)==95,"actual native virtual95 fast-forward");
    c.r[4].sd[0]=text;invoke(c,0x132584);check(c.r[2].w[0]!=0,"actual native virtual95 completion");
    std::cout<<"actual original AOT virtual95 classifier/measure/fast-forward/completion PASS; width_fixed="<<width<<"\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
'''


class NativeOverlayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage')
        cls.out = Path(os.environ['AGENT_OUT_DIR']) / 'native-text-overlay'
        cls.out.mkdir()
        cls.source = ar.Source(PRIVATE / 'retail-files')
        cls.catalog = comp.load_json(PRIVATE / 'localization/retail-catalog.json')
        cls.id = 'Event/1.evd:dialogue/28'
        cls.row = next(r for r in cls.catalog['records'] if r['id'] == cls.id)
        cls.overlay = {'format': ar.OVERLAY_FORMAT, 'binding': comp.BINDING,
                       'targets': {cls.id: {'source_sha256': cls.row['source_sha256'],
                                          'segments': [{'kind': 'text', 'text': 'Папа, ты здесь? Да!'}]}}}
        cls.font = comp.font_pairs(cls.source.executable.read_bytes())
        entry = next(e for e in cls.source.entries if e.name == 'Event/1.evd')
        cls.evd = cls.source.read(entry)
        cls.evdpath = cls.out / 'event1.evd'
        cls.evdpath.write_bytes(cls.evd)
        cls.package = comp.compile_package(cls.source, cls.catalog, cls.overlay)
        cls.pkgpath = cls.out / 'smoke.at1ru'
        cls.pkgpath.write_bytes(cls.package)
        (cls.out/'smoke.overlay.json').write_text(json.dumps(cls.overlay, ensure_ascii=False, indent=2)+'\n')
        cls.probe = cls.out / 'virtual-probe.cpp'
        cls.probe.write_text(VIRTUAL_PROBE.replace('@FIXTURE@', (PROJECT/'tests/native_text_overlay_test.cpp').as_posix()))
        cls.lexe = cls.out / 'contracts'
        cls.cxx = str(WORKSPACE / 'toolchains/clang-18.1.3/bin/clang++')
        cls.includes = ['-I'+str(PROJECT/'native'), '-I'+str(RUNTIME/'include')]
        command([cls.cxx, '-std=c++20', '-O1', '-g0', '-Wall', '-Wextra', *cls.includes,
                 PROJECT / 'tests/native_text_overlay_test.cpp', PROJECT / 'native/at1_font_raster.cpp', PROJECT / 'native/at1_ui_text.cpp', PROJECT / 'native/at1_name_text.cpp', PROJECT / 'native/at1_story_controls.cpp', '-o', cls.lexe])
    def raw_generated(self):
        path = os.environ.get('AT1_GENERATED')
        if not path:
            self.skipTest('requires fresh raw AT1_GENERATED (tests/run_portable.py --aot)')
        return Path(path)

    def lowered(self, text, version=2):
        overlay = copy.deepcopy(self.overlay)
        overlay['targets'][self.id]['segments'][0]['text'] = text
        return comp.compile_package(self.source, self.catalog, overlay, version)

    def test_nemo_arrival_marker_follows_real_text_publication_once(self):
        result = subprocess.run([str(self.lexe), 'nemo-arrival', str(PROJECT/'localization/ru-opening/opening.at1ru'),
                                 str(self.source.executable), str(self.source.rpk)],
                                capture_output=True, text=True, check=True)
        self.assertEqual([line for line in result.stderr.splitlines() if line.startswith('[at1-story]')],
                         ['[at1-story] nemo-arrival source=Event/44.evd:dialogue/0 status=published'])

    def test_installed_editable_story_roundtrip_and_runtime_publication(self):
        story = PROJECT / 'localization/ru-opening/opening.at1ru'
        shipped = story.with_suffix('.at1text')
        payload = story.read_bytes()
        fresh = editor.export_edits(payload)
        pristine = self.out / 'opening-unedited.at1text'
        pristine.write_bytes(fresh.encode('utf-8'))
        shipped_text = shipped.read_text(encoding='utf-8')
        def editable_runs(text):
            return {tuple(line.split('\t', 2)[:2]): line.split('\t', 2)[2]
                    for line in text.splitlines()[1:] if line and not line.startswith('#')}
        baseline_runs, authored_runs = map(editable_runs, (fresh, shipped_text))
        self.assertEqual(baseline_runs.keys(), authored_runs.keys())
        authored_changes = {
            ('Event/1.evd:dialogue/67', '0'), ('Event/1.evd:dialogue/67', '1'),
            ('Event/1.evd:dialogue/67', '2'), ('Event/1.evd:dialogue/83', '1'),
        }
        self.assertEqual({key for key in baseline_runs if baseline_runs[key] != authored_runs[key]}, authored_changes)
        original = {}
        offset = editor.PACKAGE_HEADER.size
        for _ in range(editor.PACKAGE_HEADER.unpack_from(payload)[-1]):
            event, ordinal, _, _, text_size, evd_size, _, _ = editor.ROW_HEADER.unpack_from(payload, offset)
            offset += editor.ROW_HEADER.size + evd_size
            record = f'choice/{(ordinal >> 16) & 0x7fff}/{ordinal & 0xffff}' if ordinal & 0x80000000 else f'dialogue/{ordinal}'
            original[f'Event/{event}.evd:{record}'] = payload[offset:offset+text_size].hex()
            offset += text_size
        self.assertEqual(len(original), 1404)
        args = [self.lexe, 'story-edits', story, self.source.executable, self.source.rpk]
        base = command([*args, pristine])
        self.assertIn('edited_parts=0 edited_records=0', base.stderr)
        self.assertEqual(dict(row.split('\t') for row in base.stdout.splitlines()), original)
        published = command([*args, shipped])
        self.assertIn('edited_parts=4 edited_records=2', published.stderr)
        published_rows = dict(row.split('\t') for row in published.stdout.splitlines())
        self.assertEqual(published_rows.keys(), original.keys())
        self.assertEqual({key for key in original if published_rows[key] != original[key]},
                         {key for key, _ in authored_changes})

        dialogue = 'Event/57.evd:dialogue/3'
        choice = 'Event/57.evd:choice/0/0'
        header = shipped.read_text(encoding='utf-8').split('\n', 1)[0]
        edited = self.out / 'opening-edited.at1text'
        edited.write_bytes(f'\ufeff{header}\r\n{choice}\t0\tЕщё!\r\n{dialogue}\t0\tЁж\\nидёт…\r\n'.encode())
        applied = command([*args, edited])
        self.assertIn('edited_parts=2 edited_records=2', applied.stderr)
        actual = dict(row.split('\t') for row in applied.stdout.splitlines())
        self.assertEqual(actual.pop(choice), ('Ещё'.encode('cp932') + comp.VIRTUAL_ASCII['!'] + b'\0').hex())
        self.assertEqual(bytes.fromhex(actual.pop(dialogue)),
                         'Ёж'.encode('cp932') + b'CR' + 'идёт'.encode('cp932') + comp.VIRTUAL_PUNCTUATION['…']
                         + bytes.fromhex(original.pop(dialogue))[len('Пока MP не закончились, нажми кнопку')*2:])
        original.pop(choice)
        self.assertEqual(actual, original)

        for row, message in [
            (f'{choice}\t0\tЕщё\\nда', 'choice text cannot add line breaks'),
            (f'{choice}\t0\tЕщё\n{choice}\t0\tДа', 'duplicate dialogue part'),
            (f'{choice}\t0\t🚀', 'unsupported translation character'),
            (f'{dialogue}\t0\t' + 'Ё'*256, 'native uint8 glyph capacity'),
            (f'{choice}\t99\tДа', 'part number is absent'),
            ('Event/999.evd:dialogue/0\t0\tДа', 'record absent from package'),
        ]:
            with self.subTest(message=message):
                edited.write_text(f'{header}\n{row}\n', encoding='utf-8')
                result = subprocess.run(list(map(str, [*args, edited])), text=True, capture_output=True, timeout=60)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(message, result.stderr)
        edited.write_bytes(b'AT1TEXT1\t' + b'0'*64 + b'\n')
        result = subprocess.run(list(map(str, [*args, edited])), text=True, capture_output=True, timeout=60)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn('do not match this .at1ru package', result.stderr)

    def authored_v4(self):
        path = PRIVATE / 'localization/ru-opening/delivery/opening-ru.overlay.json'
        if not path.is_file():
            self.skipTest('requires accepted retail opening-ru.overlay.json')
        overlay = comp.load_json(path)
        # Two shared-EVD rows separated by a row from another event. Keep the
        # accepted authored text and the source-bound CR/IM03/CR controls.
        keys = ['Event/57.evd:choice/0/0', 'Event/44.evd:dialogue/0', 'Event/57.evd:dialogue/3']
        overlay['targets'] = {key: overlay['targets'][key] for key in keys}
        return keys, overlay

    def test_v4_export_native_roundtrip(self):
        keys, overlay = self.authored_v4()
        v3 = comp.compile_package(self.source, self.catalog, overlay, version=3)
        v4 = comp.compile_package(self.source, self.catalog, overlay, version=4)
        original_lines = editor.export_edits(v3).splitlines()
        v4_package = self.out / 'authored-v4.at1ru'
        v4_package.write_bytes(v4)
        v4_text = self.out / 'authored-v4.at1text'
        command([sys.executable, PROJECT / 'tools/export_native_text_edits.py', v4_package, v4_text])
        header, *lines = v4_text.read_text(encoding='utf-8').splitlines()
        self.assertEqual(header, 'AT1TEXT1\t' + hashlib.sha256(v4).hexdigest())
        parts = [line for line in lines if not line.startswith('#')]
        self.assertEqual(parts, [line for line in original_lines[1:] if not line.startswith('#')])
        self.assertEqual([line.rsplit('\t', 1)[0] for line in parts],
                         [f'{keys[0]}\t0', f'{keys[1]}\t0', *(f'{keys[2]}\t{i}' for i in range(3))])

        v3_package = self.out / 'authored-v3.at1ru'
        v3_package.write_bytes(v3)
        v3_text = self.out / 'authored-v3.at1text'
        v3_text.write_text('\n'.join(original_lines) + '\n', encoding='utf-8')
        args = [self.lexe, 'story-edits']
        bound = [self.source.executable, self.source.rpk]
        baseline = command([*args, v3_package, *bound, v3_text])
        v4_result = command([*args, v4_package, *bound, v4_text])
        self.assertIn('edited_parts=0 edited_records=0', v4_result.stderr)
        self.assertEqual(v4_result.stdout, baseline.stdout)
        original = {key: bytes.fromhex(raw) for key, raw in (row.split('\t') for row in baseline.stdout.splitlines())}
        self.assertEqual(list(original), keys)

        # Edit exactly the run between IM03 and the following CR and one choice.
        v4_text.write_text(f'{header}\n{keys[0]}\t0\tЖ\n{keys[2]}\t1\tЖ\n', encoding='utf-8')
        edited = command([*args, v4_package, *bound, v4_text])
        self.assertIn('edited_parts=2 edited_records=2', edited.stderr)
        start, middle, tail = original[keys[2]].split(b'CR', 2)
        self.assertTrue(middle.startswith(b'IM03'))
        glyph = 'Ж'.encode('cp932')
        original[keys[0]] = glyph + b'\0'
        original[keys[2]] = b'CR'.join((start, b'IM03' + glyph, tail))
        self.assertEqual(edited.stdout, ''.join(f'{key}\t{raw.hex()}\n' for key, raw in original.items()))

    def test_source_bound_choice_literal_edit_roundtrip(self):
        keys = [*(f'Event/517.evd:choice/1/{i}' for i in range(4)), 'Event/660.evd:choice/2/0']
        rows = {r['id']: r for r in self.catalog['records'] if r['id'] in keys}
        text = {'kind': 'text', 'text': 'Номер №'}
        overlay = self.overlay | {'targets': {key: {'source_sha256': rows[key]['source_sha256'],
            'segments': [text if s['kind'] == 'text' else s for s in rows[key]['segments']]} for key in keys}}
        archive = self.out/'literal.at1ru'
        path = self.out/'literal.at1text'
        body = 'Номер'.encode('cp932') + comp.VIRTUAL_ASCII[' '] + b'\xf0\xa1'
        prefix = comp.VIRTUAL_ASCII['D'] + comp.VIRTUAL_ASCII['P']
        expected = {key: body + comp.VIRTUAL_ASCII[str(i+1)] + b'\0' for i, key in enumerate(keys[:-1])}
        expected[keys[-1]] = prefix + body + b'\0'
        args = [self.lexe, 'story-edits', archive, self.source.executable, self.source.rpk, path]
        for version in (3, 4):
            blob = comp.compile_package(self.source, self.catalog, overlay, version)
            if version == 4:
                self.assertEqual(blob[:8], b'AT1RU04\0')
            exported = editor.export_edits(blob)
            lines = [line for line in exported.splitlines()[1:] if not line.startswith('#')]
            self.assertEqual(lines, [f'{key}\t0\tНомер №' for key in keys])
            archive.write_bytes(blob)
            path.write_text(exported, encoding='utf-8')
            result = command(args)
            self.assertIn('edited_parts=0 edited_records=0', result.stderr)
            self.assertEqual(dict(row.split('\t') for row in result.stdout.splitlines()),
                             {key: raw.hex() for key, raw in expected.items()})
        path.write_text(exported.replace('Номер №', 'Ж №'), encoding='utf-8')
        result = command(args)
        self.assertIn('edited_parts=5 edited_records=5', result.stderr)
        self.assertEqual(dict(row.split('\t') for row in result.stdout.splitlines()),
                         {key: raw.replace('Номер'.encode('cp932'), 'Ж'.encode('cp932')).hex()
                          for key, raw in expected.items()})

        # Rehash wire mutations: refusal has to come from the source edge, not
        # from a stale checksum. Mutate each edge family independently.
        for key, forged in ((keys[0], body + comp.VIRTUAL_ASCII['4'] + b'\0'),
                            (keys[-1], body + prefix + b'\0')):
            payload = blob[:-32]
            self.assertEqual(payload.count(expected[key]), 1)
            payload = payload.replace(expected[key], forged)
            bad = payload + hashlib.sha256(payload).digest()
            with self.assertRaisesRegex(ValueError, 'choice literal edge/body'):
                editor.export_edits(bad)
            archive.write_bytes(bad)
            refused = subprocess.run(list(map(str, [*args[:-1], ''])), capture_output=True, text=True)
            self.assertEqual(refused.returncode, 2)
            self.assertIn(f'{key}: protected choice literal edge/body changed', refused.stderr)

        for source in (b'DPX\x82\xa0\0', b'\x82\xa0DP\0', b'DP\x82\xa01\0', b'DPCR\x82\xa0\0',
                       b'\x82\xa012\0', b'\x82\xa05\0', b'\x82\xa01\xff\0', b'\x821\0'):
            self.assertFalse(comp.choice_literal(source), source)
        for raw in (b'DP\x82\xa0\0', b'\x82\xa01\0'):
            with self.assertRaisesRegex(ValueError, 'unsupported'):
                comp.layout(raw, 13, 3)
        payload = blob[:-32].replace(expected[keys[-1]], expected[keys[-1]].replace(b'\xf0\xa1', b'\xf0\xa2'))
        with self.assertRaisesRegex(ValueError, 'unsupported private story glyph'):
            editor.export_edits(payload + hashlib.sha256(payload).digest())

    def test_v4_export_refuses_malformed_packages(self):
        keys, overlay = self.authored_v4()
        v4 = comp.compile_package(self.source, self.catalog, overlay, version=4)
        payload = v4[:-32]
        second = 112 + 40 + struct.unpack_from('<I', payload, 116)[0]
        first_row = second + 40 + struct.unpack_from('<I', payload, second + 4)[0]
        row_positions = [first_row]
        for _ in keys:
            row = row_positions[-1]
            row_positions.append(row + 52 + struct.unpack_from('<I', payload, row + 16)[0])
        last_row = row_positions[-2]

        def set_u32(at, value):
            return payload[:at] + struct.pack('<I', value) + payload[at + 4:]

        # Offset and hash can both match a different retail record in the same
        # EVD; this must not authenticate the requested dialogue identity.
        other = next(r for r in self.catalog['records'] if r['id'] == 'Event/57.evd:dialogue/0')
        other_span = struct.pack('<2I', other['text_offset'], len(bytes.fromhex(other['raw_hex'])))
        wrong_span = (payload[:last_row + 8] + other_span + payload[last_row + 16:last_row + 20]
                      + bytes.fromhex(other['source_sha256']) + payload[last_row + 52:])
        image = payload.index(b'IM03', last_row + 52)
        cases = [
            (payload[:8] + bytes([payload[8] ^ 1]) + payload[9:], 'retail binding drift'),
            (set_u32(104, 32769), 'format/count bound'),
            (payload[:108], 'event table count'),
            (set_u32(108, 4), 'event table count'),
            (payload[:104] + struct.pack('<2I', 32768, 2806) + payload[112:], 'event table count'),
            (payload[:second + 39], 'truncated.*event'),
            (set_u32(116, 1 << 21), 'event table field bound'),
            (set_u32(second, 57), 'duplicate.*event'),
            (payload[:152] + bytes([payload[152] ^ 1]) + payload[153:], 'event table source hash drift'),
            (set_u32(first_row, 58), 'event absent from table'),
            (set_u32(first_row + 4, 0x80000009), 'choice identity'),
            (set_u32(first_row + 8, 0xffffffff), 'row bound'),
            (set_u32(first_row + 16, 4097), 'row bound'),
            (payload[:-1], 'row bound'),
            (wrong_span, 'source span identity drift'),
            (payload[:first_row + 20] + b'\0' * 32 + payload[first_row + 52:], 'source identity drift'),
            (payload[:image] + b'IM02' + payload[image + 4:], 'protected source controls changed'),
            (payload[:image] + b'IM01' + payload[image + 4:], 'unsupported geometry/control'),
            (payload[:last_row] + payload[first_row:row_positions[1]], 'duplicate.*identity'),
            (set_u32(104, 2)[:row_positions[1]] + payload[last_row:], 'unreferenced.*event'),
            (payload + b'\0', 'EOF/trailing'),
        ]
        # Rehash every mutation so the outer checksum cannot mask a bad field.
        for mutated, diagnostic in cases:
            with self.subTest(diagnostic=diagnostic), self.assertRaisesRegex(ValueError, diagnostic):
                editor.export_edits(mutated + hashlib.sha256(mutated).digest())
        with self.assertRaisesRegex(ValueError, 'checksum drift'):
            editor.export_edits(v4[:-1] + bytes([v4[-1] ^ 1]))

    def test_source_bound_first_scene_smoke(self):
        self.assertEqual(self.source.binding, comp.BINDING)
        self.assertEqual(self.row['source_text'], '親父ー！！')
        self.assertEqual(self.row['text_offset'], 2100)
        self.assertEqual(len('Папа！'.encode('cp932'))+1, len(bytes.fromhex(self.row['raw_hex'])))
        self.assertEqual(self.package[-32:], hashlib.sha256(self.package[:-32]).digest())
        self.assertTrue(self.package.endswith(self.package[-32:]))

    def test_binary_guard_unchanged(self):
        compiled = ar.compile_overlay(self.catalog, self.overlay)
        with self.assertRaisesRegex(ar.FormatError, 'Unverified new glyphs'):
            ar.binary_targets(self.catalog, compiled)

    def test_no_expansion(self):
        with self.assertRaisesRegex(ValueError, 'expanded'):
            self.lowered('Папаа！', version=1)

    def test_shorter_target(self):
        self.assertNotEqual(self.lowered('Па'), self.package)

    def test_unicode_rejections(self):
        for text in ('🙂', '\ud800', 'П\0а', 'é'):
            with self.subTest(text=repr(text)), self.assertRaises((ValueError, ar.FormatError, UnicodeError)):
                self.lowered(text)

    def test_all_66_strict_cp932_and_mainfont_gaps(self):
        pairs = [c.encode('cp932', errors='strict') for c in comp.RUSSIAN]
        self.assertEqual(len(set(pairs)), 66)
        self.assertTrue(all(len(b)==2 and b.decode('cp932')==c for c,b in zip(comp.RUSSIAN,pairs)))
        self.assertFalse(set(pairs) & self.font)

    def test_opaque_controls_exact_and_bank_refusal(self):
        source = ar.text_segments('親CR父CLREー')
        target = ar.text_segments('ПCRаCLREп')
        encoded = comp.lower(source, target, self.font)
        self.assertEqual(encoded, 'П'.encode('cp932')+b'CR'+'а'.encode('cp932')+b'CLRE'+'п'.encode('cp932')+b'\0')
        for bad in (ar.text_segments('ПCRаCLBLп'), ar.text_segments('ПCLREаCRп'), ar.text_segments('Пап')):
            with self.assertRaises((ValueError, ar.FormatError)):
                comp.lower(source, bad, self.font)
        for text in ('親F1父', '親#0父'):
            seg = ar.text_segments(text)
            with self.assertRaisesRegex(ValueError, 'unproved bank'):
                comp.lower(seg, seg, self.font)

    def test_schema_duplicate_json_eof(self):
        p = self.out/'bad.json'
        for value in ('{"targets": {}, "targets": {}}', '{} {}', '{"a": NaN}'):
            p.write_text(value)
            with self.assertRaises(ValueError):
                comp.load_json(p)
        p.write_bytes(b'0'*100)
        with self.assertRaisesRegex(ValueError, 'bound'):
            comp.load_json(p, 99)
        target = copy.deepcopy(self.overlay)
        target['extra'] = True
        with self.assertRaisesRegex(ValueError, 'schema'):
            comp.compile_package(self.source, self.catalog, target)

    def test_duplicate_catalog_id_and_resource(self):
        for field in ('records', 'resources'):
            cat = dict(self.catalog)
            cat[field] = [*cat[field], cat[field][0]]
            with self.assertRaisesRegex(ValueError, 'duplicate catalog'):
                comp.compile_package(self.source, cat, self.overlay)

    def test_source_and_binding_drift(self):
        for field, value in [('raw_hex','0000'), ('text_offset',2104), ('header_words',[1]*5), ('resource_sha256','0'*64)]:
            cat = dict(self.catalog)
            row = dict(self.row)
            row[field] = value
            cat['records'] = [row if r['id']==self.id else r for r in self.catalog['records']]
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, 'drift'):
                comp.compile_package(self.source, cat, self.overlay)
        overlay = copy.deepcopy(self.overlay)
        overlay['binding']['elf_sha256'] = '0'*64
        with self.assertRaises((ValueError, ar.FormatError)):
            comp.compile_package(self.source, self.catalog, overlay)

    def test_multiple_targets_and_choices_rejected(self):
        overlay = copy.deepcopy(self.overlay)
        row = next(r for r in self.catalog['records'] if r['kind']=='choice')
        overlay['targets'] = {row['id']: {'source_sha256': row['source_sha256'], 'segments': row['segments']}}
        with self.assertRaisesRegex(ValueError, 'dialogue'):
            comp.compile_package(self.source, self.catalog, overlay)
        overlay['targets'].update(copy.deepcopy(self.overlay['targets']))
        with self.assertRaisesRegex(ValueError, 'dialogue'):
            comp.compile_package(self.source, self.catalog, overlay)

    def test_v2_expansion_ascii_newlines_and_boundaries(self):
        source = [{'kind':'text','text':'親父'}]
        authored = 'CR # F1 Tag Latin 0123.,!? "\' «Ёж» — да\u2028Новая строка'
        target = [{'kind':'text','text':authored}]
        original = copy.deepcopy(target)
        raw = comp.lower(source,target,self.font)
        self.assertEqual(target,original)
        self.assertEqual(comp.layout(raw,13)['glyphs'], len(authored)-1)
        self.assertEqual(raw.count(b'CR'),1)  # literal CR in text is virtual, only U2028 is native CR
        for c in range(32,127):
            with self.subTest(ascii=c):
                b = comp.lower(source,[{'kind':'text','text':chr(c)}],self.font)
                self.assertEqual(len(b),3)
                self.assertGreater(b[0],127)
        self.assertEqual(comp.layout(('П'*255).encode('cp932')+b'\0',13)['glyphs'],255)
        for text in ('П'*256,'\u2028'*20):
            with self.assertRaisesRegex(ValueError,'capacity'):
                comp.lower(source,[{'kind':'text','text':text}],self.font)
        self.assertEqual(comp.layout(b'CR'*19+b'\0',13)['max_line_index'],19)
        for tag in ('SC01','IM00','SP00','VB00','WF00','4X','RG000000','ALff','TGXY000000'):
            segments = ar.text_segments('親'+tag+'父')
            with self.subTest(tag=tag),self.assertRaisesRegex(ValueError,'control|bank'):
                comp.lower(segments,segments,self.font)
        for text in ('Латинa','Папа!'):
            with self.assertRaises((ValueError,ar.FormatError)):
                self.lowered(text,version=1)

    def test_v2_multiple_resources_and_five_slots(self):
        overlay = copy.deepcopy(self.overlay)
        for key in ('Event/1.evd:dialogue/2','Event/99.evd:dialogue/0'):
            row = next(r for r in self.catalog['records'] if r['id']==key)
            overlay['targets'][key] = {'source_sha256':row['source_sha256'],'segments':[{'kind':'text','text':'Другой диалог.'}]}
        data = comp.compile_package(self.source,self.catalog,overlay)
        self.assertEqual(struct.unpack_from('<I',data,104)[0],3)
        path = self.out/'multi.at1ru'
        path.write_bytes(data)
        self.assertIn('five slot immutable generation lifetime PASS',command([self.lexe,'multi',path,self.source.executable,self.source.rpk]).stdout)
        with self.assertRaisesRegex(ValueError,'V1 admits one dialogue'):
            comp.compile_package(self.source,self.catalog,overlay,version=1)

    def test_large_v4_crosses_old_host_index_bound(self):
        # ABI fixture, not translation. Keep authentic retail row/source bytes
        # and use one known-safe glyph in rows without protected controls.
        rows = [row for row in self.catalog['records']
                if len(row['segments']) == 1 and row['segments'][0]['kind'] == 'text']
        chosen = [row for row in rows if row['kind'] == 'dialogue']
        chosen.append(next(row for row in rows if row['kind'] == 'choice'))
        overlay = {'format': ar.OVERLAY_FORMAT, 'binding': comp.BINDING, 'targets': {
            row['id']: {'source_sha256': row['source_sha256'],
                        'segments': [{'kind': 'text', 'text': 'Ж'}]} for row in chosen}}
        for version in (2, 3):
            with self.assertRaisesRegex(ValueError, 'V2/V3 packages admit up to 4096'):
                comp.compile_package(self.source, self.catalog, overlay, version=version)
        blob = comp.compile_package(self.source, self.catalog, overlay, version=4)
        self.assertEqual(blob[:8], b'AT1RU04\0')
        counts = struct.unpack_from('<2I', blob, 104)
        events = {row['resource'] for row in chosen}
        self.assertEqual(counts, (len(chosen), len(events)))
        # The only payload besides one EVD per used event is the header/table,
        # 52-byte row fields, 3-byte target and final checksum.
        self.assertEqual(len(blob), 112 + sum(40 + entry['size'] for entry in self.catalog['resources']
                                              if entry['name'] in events) + len(chosen) * 55 + 32)
        path = self.out / 'large-abi.at1ru'
        path.write_bytes(blob)
        self.assertIn('large V4 dialogue/choice and immutable pool PASS',
                      command([self.lexe, 'large-v4', path, self.source.executable, self.source.rpk]).stdout)
        exported = editor.export_edits(blob)
        parts = [line for line in exported.splitlines()[1:] if not line.startswith('#')]
        self.assertEqual(parts, [f"{row['id']}\t0\tЖ" for row in chosen])

        for magic, count in [(b'AT1RU04\0', 32769), (comp.V3_MAGIC, 4097), (comp.MAGIC, 4097)]:
            with self.subTest(magic=magic, count=count):
                payload = magic + blob[8:104] + struct.pack('<I', count)
                path.write_bytes(payload + hashlib.sha256(payload).digest())
                self.assertIn('target count bound', command([
                    self.lexe, 'reject', path, self.source.executable, self.source.rpk]).stdout)

    def test_virtual_ascii_compiler_collision_and_original_preservation(self):
        self.assertEqual(len(comp.VIRTUAL_ASCII), 95)
        self.assertEqual(len(comp.VIRTUAL_PAIRS), 97)
        self.assertFalse(comp.VIRTUAL_PAIRS & self.font)
        source = [{'kind':'text','text':'親父'}]
        for c, pair in comp.VIRTUAL_ASCII.items():
            self.assertEqual(pair.decode('cp932').encode('cp932'), pair)
            self.assertEqual(comp.lower(source,[{'kind':'text','text':c}],self.font), pair+b'\0')
        for c in ('\ue000','\ue05e','\ue05f','\ue060','\ue100'):
            with self.subTest(scalar=ord(c)),self.assertRaises(ValueError):
                comp.lower(source,[{'kind':'text','text':c}],self.font)
        with self.assertRaisesRegex(ValueError,'collision'):
            comp.lower(source,[{'kind':'text','text':'A'}],self.font|{b'\xf0\x40'})
        with self.assertRaisesRegex(ValueError,'collision'):
            comp.lower(source,[{'kind':'text','text':'№'}],self.font|{b'\xf0\xa1'})
        for c in ('親','父','？','！','，','Ａ','０','\u3000'):
            self.assertEqual(comp.lower(source,[{'kind':'text','text':c}],self.font),c.encode('cp932')+b'\0')
        old = comp.compile_package(self.source,self.catalog,self.overlay,virtual_ascii=False)
        oldpath = self.out/'legacy-fullwidth.at1ru'
        oldpath.write_bytes(old)
        self.assertEqual(old[:8],self.package[:8])
        self.assertNotEqual(old,self.package)
        self.assertFalse(any(old[-32-len('Папа, ты здесь? Да!')*2-1:-32].count(pair) for pair in comp.VIRTUAL_PAIRS))

    def test_virtual_ascii_native_layout_cache_and_original_bank(self):
        exe = self.out/'virtual-probe'
        command([self.cxx,'-std=c++20','-O1','-g0','-Wall','-Wextra',*self.includes,self.probe,PROJECT/'native/at1_font_raster.cpp',PROJECT/'native/at1_ui_text.cpp',PROJECT/'native/at1_name_text.cpp',PROJECT/'native/at1_story_controls.cpp','-o',exe])
        r = command([exe,'mapping',self.source.executable,self.evdpath])
        self.assertIn('original2279 unchanged + five slots PASS; real_gdi=0',r.stdout)
        (self.out/'virtual-cpu.txt').write_text(r.stdout)
        generated = self.raw_generated()
        receipt = native_slices(generated,self.source.executable,self.out/'generated_text_slices.hpp')
        probe = self.out/'virtual-native.cpp'
        probe.write_text(VIRTUAL_NATIVE_PROBE.replace('@FIXTURE@',(PROJECT/'tests/native_text_guest_heap_test.cpp').as_posix()))
        native = self.out/'virtual-native'
        command([self.cxx,'-std=c++20','-O1','-g0','-ffunction-sections','-fdata-sections',
                 '-Wno-unused-label','-Wno-unused-variable',*self.includes,
                 '-I'+str(generated),'-I'+str(self.out),
                 '-DAT1_KERNEL_CPP="'+str(RUNTIME/'src/kernel.cpp')+'"',
                 probe,PROJECT/'native/at1_font_raster.cpp',PROJECT/'native/at1_ui_text.cpp',PROJECT/'native/at1_name_text.cpp',PROJECT/'native/at1_story_controls.cpp','-Wl,--gc-sections','-o',native])
        result = command([native])
        self.assertIn('actual original AOT virtual95 classifier/measure/fast-forward/completion PASS',result.stdout)
        (self.out/'virtual-native-receipt.json').write_text(json.dumps({'result':result.stdout,'slices_sha256':receipt},indent=2)+'\n')

    def test_empty_package(self):
        overlay = copy.deepcopy(self.overlay)
        overlay['targets'] = {}
        data = comp.compile_package(self.source, self.catalog, overlay)
        self.assertEqual(len(data), 140)
        self.assertEqual(struct.unpack_from('<I', data, 104)[0], 0)

    def test_production_kernel_and_original_native_slices(self):
        generated = self.raw_generated()
        receipt = native_slices(generated, self.source.executable, self.out/'generated_text_slices.hpp')
        exe = self.out/'kernel-native-slices'
        command([self.cxx,'-std=c++20','-O1','-g0','-ffunction-sections','-fdata-sections',
                 '-Wno-unused-label','-Wno-unused-variable',*self.includes,
                 '-I'+str(generated),'-I'+str(self.out),
                 '-DAT1_KERNEL_CPP="'+str(RUNTIME/'src/kernel.cpp')+'"',
                 PROJECT/'tests/native_text_guest_heap_test.cpp',PROJECT/'native/at1_font_raster.cpp',PROJECT/'native/at1_ui_text.cpp',PROJECT/'native/at1_name_text.cpp',PROJECT/'native/at1_story_controls.cpp','-Wl,--gc-sections','-o',exe])
        result = command([exe])
        self.assertIn('original generated allocator exact-bin + lock/interrupt success PASS',result.stdout)
        (self.out/'kernel-receipt.json').write_text(json.dumps({'scope':'production kernel + actual AOT bodies with controlled dispatch/clock, not booted game heap',
            'result':result.stdout,'slices_sha256':receipt,
            'kernel_sha256':hashlib.sha256((RUNTIME/'src/kernel.cpp').read_bytes()).hexdigest()},indent=2)+'\n')

    def test_proportional_publication_and_slot_reuse(self):
        self.assertIn('five derived buffers/reuse PASS',command([self.lexe,'contracts-prop',self.source.executable,self.evdpath]).stdout)

    def test_native_source_cache_abi_contracts(self):
        r = command([self.lexe, 'contracts', self.source.executable, self.evdpath])
        self.assertIn('contracts PASS; real_gdi=0', r.stdout)

    def test_real_generated_direct_label_instrumentation(self):
        generated = self.raw_generated()
        binding = ins.snapshot(generated, self.source.executable)
        output = self.out/'instrumented'
        result = ins.instrument(generated, output, self.source.executable, binding)
        self.assertEqual(len(result['hooks']), 9)
        changed = [n for n, h in result['files'].items() if h != binding['files'][n]]
        self.assertEqual(len(changed), 5)
        for pc, name in result['hooks'].items():
            text = (output/name).read_text()
            self.assertIn(f'L_{pc}:\n    if (ps2::at1_text::observe(c, 0x{pc}u)) return;\n', text)
        self.assertEqual(ins.inventory(generated), binding['files'])
        with self.assertRaisesRegex(ValueError, 'existing output'):
            ins.instrument(generated, output, self.source.executable, binding)
        # Compile the changed units, not only string match a fake fixture.
        for name in changed:
            command([self.cxx, '-std=c++20', '-fsyntax-only', '-Wno-unused-label', '-Wno-unused-variable',
                     *self.includes, '-I'+str(output), '-I'+str(PROJECT/'native'), output/name])

    def test_instrumenter_drift_missing_duplicate_unknown(self):
        fixture = self.out/'instrument-fixture'
        fixture.mkdir()
        (fixture/'units.hpp').write_text('')
        good = '#include "units.hpp"\n'+''.join(f'L_{pc:08X}:\n    {first}\n' for pc,(first,_) in ins.HOOKS.items())
        f = fixture/'unit_0000.cpp'
        for i, text in enumerate((good.replace('L_00131440:', 'L_00131444:'),
                                  good+'L_00131440:\n', good.replace(' - 32u', ' - 48u'))):
            f.write_text(text)
            binding = ins.snapshot(fixture, self.source.executable)
            with self.subTest(i=i), self.assertRaisesRegex(ValueError, 'missing/duplicate|unknown hook'):
                ins.instrument(fixture, self.out/f'bad-instrument-{i}', self.source.executable, binding)
        f.write_text(good)
        binding = ins.snapshot(fixture, self.source.executable)
        f.write_text(good+'// drift\n')
        with self.assertRaisesRegex(ValueError, 'hash binding drift'):
            ins.instrument(fixture, self.out/'drift-instrument', self.source.executable, binding)

    @unittest.skipUnless(WCXX, 'WINDOWS_CXX required for actual Windows GDI acceptance')
    def test_windows_virtual_ascii_gdi_and_layout(self):
        source = self.probe.read_text().replace((PROJECT/'tests/native_text_overlay_test.cpp').as_posix(),
                                              winpath(PROJECT/'tests/native_text_overlay_test.cpp').replace('\\', '/'))
        probe = self.out/'virtual-probe-win.cpp'
        probe.write_text(source)
        exe = self.out/'virtual-probe.exe'
        env = dict(os.environ)
        env['TEMP'] = env['TMP'] = winpath(self.out)
        env['WSLENV'] = ':'.join(filter(None,[env.get('WSLENV',''),'TEMP','TMP']))
        command([WCXX,'-std=c++20','-O1','-g0','-static','-Wall','-Wextra',
                 '-I'+winpath(PROJECT/'native'), '-I'+winpath(PRIVATE/'runtime-port/runtime/include'),winpath(probe),winpath(PROJECT/'native/at1_font_raster.cpp'),winpath(PROJECT/'native/at1_ui_text.cpp'),winpath(PROJECT/'native/at1_name_text.cpp'),winpath(PROJECT/'native/at1_story_controls.cpp'),'-lgdi32','-lbcrypt','-o',winpath(exe)],env=env)
        exe.chmod(0o700)
        profiles = json.loads((PROJECT/'assets/fonts/profiles.json').read_text())['profiles']
        def font_args(profile):
            return [winpath(PROJECT/profile['file']),profile['family'],str(profile['weight']),
                    str(profile['em_height_px']),str(profile['baseline_from_tile_top_px'])]
        for profile in profiles:
            with self.subTest(gdi_numero=profile['id']):
                self.assertIn('numero GDI fixed/proportional PASS',
                              command([exe, 'numero-gdi', *font_args(profile)], env=env).stdout)
        profile = profiles[0]
        args = font_args(profile)
        result = command([exe,'gdi',winpath(self.source.executable),winpath(self.pkgpath),winpath(self.source.rpk),winpath(self.out),*args],env=env)
        self.assertIn('original2279 unchanged + five slots PASS; real_gdi=1',result.stdout)
        documents = [json.loads(line) for line in result.stdout.splitlines() if line.startswith('{')]
        metrics, smoke = documents
        self.assertEqual(len(metrics['glyphs']),95)
        for row in metrics['glyphs']:
            self.assertEqual(row['pair'],int.from_bytes(comp.VIRTUAL_ASCII[chr(row['scalar'])],'big'))
        tiles = (self.out/'ascii-95.tiles').read_bytes()
        self.assertEqual(len(tiles),95*288)
        self.assertFalse(any(tiles[:288]))
        self.assertTrue(all(any(tiles[i*288:(i+1)*288]) for i in range(1,95)))
        owned = (self.out/'owned.tiles').read_bytes()
        self.assertEqual(len(owned),163*288)
        self.assertTrue(any(owned[-288:]))  # real Windows GDI, no fallback/blank №
        phrase = self.overlay['targets'][self.id]['segments'][0]['text']
        self.assertEqual(len(smoke['smoke_advances_fixed']),len(phrase))
        # A no-window tile composite, not a game screenshot. Native fixed-unit
        # advances from the production planner are normalized back to tile space.
        width, height = (smoke['smoke_width_fixed']*24+351)//352+32, 32
        pixels = bytearray(width*height)
        pen = 0
        for char,advance in zip(phrase,smoke['smoke_advances_fixed']):
            index = comp.RUSSIAN.index(char) if char in comp.RUSSIAN else 66+ord(char)-32
            tile = owned[index*288:(index+1)*288]
            left = 4+(pen*24+176)//352
            for y in range(24):
                for x in range(24):
                    value = ((tile[y*12+x//2]>>((x%2)*4))&15)*17
                    pixels[(y+4)*width+left+x] = max(pixels[(y+4)*width+left+x],value)
            pen += advance
        def chunk(tag,data):
            return struct.pack('>I',len(data))+tag+data+struct.pack('>I',zlib.crc32(tag+data))
        scanlines = b''.join(b'\0'+pixels[y*width:(y+1)*width] for y in range(height))
        png = (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>2I5B',width,height,8,0,0,0,0))
               +chunk(b'IDAT',zlib.compress(scanlines))+chunk(b'IEND',b''))
        (self.out/'virtual-smoke.png').write_bytes(png)
        receipt = {'scope':'actual-no-window-Windows-GDI-virtual-ASCII-not-game',
                   'font_profile':profile,'font_pairs':len(self.font),'virtual_collisions':0,
                   'package_sha256':hashlib.sha256(self.package).hexdigest(),
                   'tiles_sha256':hashlib.sha256(tiles).hexdigest(),**metrics,**smoke,
                   'result':result.stdout,'source_sha256':{n:hashlib.sha256((PROJECT/n).read_bytes()).hexdigest() for n in
                       ('native/at1_text_overlay.cpp','native/at1_text_overlay.hpp','tools/compile_native_text_overlay.py','tests/test_native_text_overlay.py')}}
        (self.out/'virtual-gdi-receipt.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n')

    @unittest.skipUnless(WCXX, 'WINDOWS_CXX required for actual Windows GDI acceptance')
    def test_windows_actual_gdi_package_and_cache(self):
        exe = self.out/'native-text-test.exe'
        env = dict(os.environ)
        env['TEMP'] = env['TMP'] = winpath(self.out)
        env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV',''), 'TEMP', 'TMP']))
        command([WCXX, '-std=c++20', '-O1', '-g0', '-static', '-Wall', '-Wextra',
                 '-I'+winpath(PROJECT/'native'), '-I'+winpath(PRIVATE/'runtime-port/runtime/include'),
                 winpath(PROJECT/'tests/native_text_overlay_test.cpp'), winpath(PROJECT/'native/at1_font_raster.cpp'), winpath(PROJECT/'native/at1_ui_text.cpp'),winpath(PROJECT/'native/at1_name_text.cpp'), winpath(PROJECT/'native/at1_story_controls.cpp'), '-lgdi32','-lbcrypt', '-o', winpath(exe)], env=env)
        exe.chmod(0o700)  # native Windows producer creates a non-executable WSL inode
        profiles = json.loads((PROJECT/'assets/fonts/profiles.json').read_text())
        profile = profiles['profiles'][0]
        fargs = [winpath(PROJECT/profile['file']), profile['family'], str(profile['weight']),
                 str(profile['em_height_px']), str(profile['baseline_from_tile_top_px'])]
        r = command([exe, 'glyph', winpath(self.out), *fargs, 'proportional'], env=env)
        self.assertIn('actual Windows GDI 66 nonzero distinct tiles PASS', r.stdout)
        tileblob = (self.out/'russian-66.tiles').read_bytes()
        tiles = [tileblob[i:i+288] for i in range(0,len(tileblob),288)]
        self.assertEqual(len(tiles), 66)
        self.assertEqual(len(set(tiles)), 66)
        self.assertTrue(all(any(t) for t in tiles))
        pgm = (self.out/'russian-66.pgm').read_bytes()
        self.assertTrue(pgm.startswith(b'P5\n308 168\n255\n'))
        pixels = pgm[len(b'P5\n308 168\n255\n'):]
        self.assertEqual(len(pixels), 308*168)
        def chunk(tag, data):
            return struct.pack('>I', len(data))+tag+data+struct.pack('>I', zlib.crc32(tag+data))
        scanlines = b''.join(b'\0'+pixels[y*308:(y+1)*308] for y in range(168))
        png = (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR', struct.pack('>2I5B',308,168,8,0,0,0,0))
               +chunk(b'IDAT', zlib.compress(scanlines))+chunk(b'IEND',b''))
        (self.out/'russian-66.png').write_bytes(png)
        for c in comp.RUSSIAN:
            self.assertIn(f'{ord(c):x}:{c.encode("cp932").hex()}', r.stdout)
        for field,value in ((1,'M PLUS Rounded 1c'),(2,'400'),(3,'22'),(4,'0')):
            bad = fargs.copy()
            bad[field] = value
            self.assertIn('font refused:', command([exe,'font-reject',*bad],env=env).stdout)
        self.assertIn('explicit private bundled TTF',command([exe,'font-missing',winpath(self.pkgpath),winpath(self.source.executable),winpath(self.source.rpk)],env=env).stdout)
        r = command([exe, 'configured', winpath(self.pkgpath), winpath(self.source.executable), winpath(self.source.rpk), *fargs], env=env)
        self.assertIn('contracts PASS; real_gdi=1', r.stdout)
        self.assertIn('five derived buffers/reuse PASS; real_gdi=1',command([exe,'configured-prop',winpath(self.pkgpath),winpath(self.source.executable),winpath(self.source.rpk),*fargs],env=env).stdout)
        legacy = comp.compile_package(self.source,self.catalog,self.overlay,virtual_ascii=False)
        legacy_path = self.out/'legacy-fullwidth.at1ru'
        legacy_path.write_bytes(legacy)
        self.assertIn('five derived buffers/reuse PASS; real_gdi=1',command([exe,'configured-prop',winpath(legacy_path),winpath(self.source.executable),winpath(self.source.rpk),*fargs],env=env).stdout)
        empty_overlay = copy.deepcopy(self.overlay)
        empty_overlay['targets'] = {}
        empty = comp.compile_package(self.source, self.catalog, empty_overlay)
        empty_path = self.out/'empty.at1ru'
        empty_path.write_bytes(empty)
        self.assertIn('empty configured no-op PASS', command([exe, 'empty', winpath(empty_path), winpath(self.source.executable), winpath(self.source.rpk)], env=env).stdout)
        # Package EOF, checksum, and actual source mismatch use the public native loader.
        extra = empty[:-32]+b'\x99'
        extra += hashlib.sha256(extra).digest()
        target_len = len(comp.lower(self.row['segments'],self.overlay['targets'][self.id]['segments'],self.font))
        unknown = self.package[:-32-target_len]+b'\xf0\xa1'+self.package[-32-target_len+2:-32]
        unknown += hashlib.sha256(unknown).digest()
        for tag, blob, elf in [('retired-v1', self.lowered('Папа！',version=1), self.source.executable),
                               ('checksum', self.package[:-1]+b'X', self.source.executable),
                               ('virtual-unknown', unknown, self.source.executable),
                               ('trailing', self.package+b'\0', self.source.executable),
                               ('valid-checksum-extra-field', extra, self.source.executable),
                               ('elf', self.package, self.evdpath)]:
            p = self.out/f'bad-{tag}.at1ru'
            p.write_bytes(blob)
            self.assertIn('config refused:', command([exe, 'reject', winpath(p), winpath(elf), winpath(self.source.rpk)], env=env).stdout)
        receipt = {'scope': 'actual-no-window-Windows-GDI-not-game-art-acceptance', 'letters':66,
                   'font_profile':profile, 'tile_placement':'GDI-pen-bearing-proportional', 'nonzero_distinct':len(set(tiles)), 'tiles_sha256':hashlib.sha256(tileblob).hexdigest(),
                   'glyph_order':[f'U+{ord(c):04X}' for c in comp.RUSSIAN],
                   'package_sha256':hashlib.sha256(self.package).hexdigest(),
                   'smoke_id':self.id, 'target':'Папа, ты здесь? Да!', 'font_verified_in_game':False}
        receipt['adapter_sources'] = {n:hashlib.sha256((PROJECT/n).read_bytes()).hexdigest() for n in
                                      ('native/at1_text_overlay.hpp','native/at1_text_overlay.cpp',
                                       'tools/compile_native_text_overlay.py','tools/instrument_text_units.py',
                                       'tests/test_native_text_overlay.py','tests/native_text_overlay_test.cpp')}
        (self.out/'receipt.json').write_text(json.dumps(receipt, ensure_ascii=False, indent=2)+'\n')
        print('Windows GDI: 66/66 nonzero distinct tiles; actual package admission/cache/ABI and configured empty no-op PASS')


if __name__ == '__main__':
    unittest.main(verbosity=2)
