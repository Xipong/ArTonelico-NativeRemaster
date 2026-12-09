"""Exact common named-balloon draw closure; private AOT slices stay in tmp_path.

No game/GS launch. The actual 119060 -> list -> type dispatch, 14/25/0
producers and final packet builders run. Texture/cache/state-only callees are
bounded stubs, never replacements for a geometry or packet-producing consumer.
"""
from __future__ import annotations
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import sys
import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[3]


def test_actual_common_named_balloon_resource_closure(tmp_path):
    elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    baseline = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
    include = ROOT/'upstream/runtime/runtime/include'
    if elf is None or baseline is None or not elf.is_file() or not baseline.is_dir():
        pytest.skip('private exact retail ELF/AOT required; no game data downloaded')
    spec = importlib.util.spec_from_file_location('wide_named_hooks', ROOT/'tools/instrument_widescreen_units.py')
    wide = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(wide)
    output = tmp_path/'wide'
    wide.instrument(baseline, output, elf, wide.snapshot(baseline, elf))
    # Auxiliary consumers are NOT trusted merely because a fresh snapshot exists.
    sys.path.insert(0, str(ROOT/'tools'))
    import instrument_dialogue_pointer_units as dialogue
    for unit, digest in AUXILIARY_PINS.items():
        original = (baseline/f'unit_{unit}.cpp').read_bytes()
        if unit == '0010':
            original = dialogue.original_unit('unit_0010.cpp', original.decode()).encode()
        assert hashlib.sha256(original).hexdigest() == digest
    text = {u: (output/f'unit_{u}.cpp').read_text() for u in ('0005','0006','0007','0008','000F','0010')}
    def part(u, lo, hi):
        t = text[u]
        return t[t.index(f'L_{lo:08X}:'):t.index(f'L_{hi:08X}:')]
    def stopped(body):
        # Every omitted fallthrough has a trap IN PLACE, not just at missing gotos.
        return body + '\nthrow std::runtime_error("removed fallthrough");\n'
    def wrap(name, body, entries=''):
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        traps = ''.join(f'{l}:throw std::runtime_error("unselected edge {l}");\n' for l in sorted(missing))
        return f'void {name}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{{entries}\n{body}\nthrow std::runtime_error("slice end");\n{traps}}}\n'
    def dispatch(u, selected):
        entries = {int(pc,16): i for i,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]+);',text[u])}
        return 'switch(entry){'+''.join(f'case {entries[pc]}u:goto L_{pc:08X};' for pc in selected)+f'default:throw std::runtime_error("unselected entry {u}:"+std::to_string(entry));}}'

    code = '''#include "ps2/generated.hpp"
#include "at1_text_overlay.hpp"
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include <stdexcept>
#include <vector>
using namespace ps2;
// This source-geometry fixture has no loaded native text overlay. Keep the
// current guard in the emitted slice and exercise its inactive continuation.
namespace ps2::at1_text {
bool observe(Cpu &,std::uint32_t pc) {
 if(pc!=0x1401e0)throw std::runtime_error("unexpected text guard");return false;
}
}
void native5(Cpu&,std::uint32_t,std::uint32_t);
void native6(Cpu&,std::uint32_t,std::uint32_t);
void native7(Cpu&,std::uint32_t,std::uint32_t);
void native8(Cpu&,std::uint32_t,std::uint32_t);
void native_tails(Cpu&,std::uint32_t,std::uint32_t);
std::vector<unsigned> drawn_records;
void unit_0005(Cpu &c,std::uint32_t e,std::uint32_t d){native5(c,e,d);}
void unit_0006(Cpu &c,std::uint32_t e,std::uint32_t d){native6(c,e,d);}
void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){native7(c,e,d);}
void unit_0008(Cpu &c,std::uint32_t e,std::uint32_t d){native8(c,e,d);}
void unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){if(e!=378)throw std::runtime_error("dialogue callee");native_tails(c,0,d);}
void unit_0003(Cpu &c,std::uint32_t e,std::uint32_t){
 if(e!=92&&e!=108&&e!=175&&e!=247&&e!=251)throw std::runtime_error("texture/state callee");c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){
 if(e!=290&&e!=255)throw std::runtime_error("texture/opacity callee");c.pc=c.r[31].w[0];}
void unit_0001(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected queue flush");}
'''
    # Record actual list consumers, not the low-level resource whitelist result.
    header = part('0005',0x116588,0x116690)
    table_line = next(l for l in header.splitlines() if 'entries_0005' in l)
    # Keep the real resident switch-table load/PC; only narrow its host dispatch.
    header = header.replace(table_line,
        '    switch(c.r[15].w[0]){case 0x11700c:goto L_0011700C;case 0x117d6c:goto L_00117D6C;'
        'case 0x118b58:return native6(c,1000u,depth);default:throw std::runtime_error("non-common kind");}')
    header = header.replace('L_00116588:\n','L_00116588:\n    drawn_records.push_back(c.r[5].w[0]);\n',1)
    body5 = ''.join(stopped(part('0005',lo,hi)) for lo,hi in (
        (0x1147e8,0x114a90),(0x114ccc,0x114f44),(0x1158f0,0x115948),
        (0x1163b0,0x116420)))
    body5 += stopped(header)
    body5 += stopped(part('0005',0x11700c,0x117164))
    body5 += stopped(part('0005',0x117d6c,0x117dec))
    body5 += stopped(part('0005',0x117e5c,0x117e70))
    code += wrap('native5',body5,dispatch('0005',[0x1147e8,0x114a28,0x114ccc,0x1158f0,0x1163b0,0x116588]))
    body6 = stopped(part('0006',0x118b58,0x118b98)) + stopped(part('0006',0x118fe4,0x119088))
    code += wrap('native6',body6,'if(entry==1000u)goto L_00118B58;'+dispatch('0006',[0x118fe4,0x119030,0x119060]))
    # Native init sets +35=1. The type-14 common body therefore selects 120cec,
    # scaled edges + four corners, NOT an invented 24-pixel power-of-two path.
    start7 = part('0007',0x11fdd0,0x11ff10)
    first_call = next(l for l in start7.splitlines() if 'unit_0008(c, 71u' in l)
    start7 = start7[:start7.index(first_call)+len(first_call)]
    code += wrap('native7',stopped(part('0007',0x11fbf0,0x11fc64))+stopped(start7),dispatch('0007',[0x11fbf0,0x11fdd0]))
    code += wrap('native8',stopped(part('0008',0x120cec,0x120f24))+stopped(part('0008',0x123b90,0x123f40)),dispatch('0008',[0x120cec,0x123b90,0x123bd8]))
    tails = part('000F',0x13f7bc,0x13f9e4)
    table_line = next(l for l in tails.splitlines() if 'entries_000F' in l)
    data = elf.read_bytes()
    targets = sorted(set(struct.unpack_from('<8I',data,0x98a2b0-0xff000)))
    tails = tails.replace(table_line,'    switch(c.r[15].w[0]){'+''.join(f'case 0x{a:x}:goto L_{a:08X};' for a in targets)+'default:throw std::runtime_error("tail table");}')
    code += wrap('native_tails',tails)
    ordinary = part('000F',0x13fea0,0x13fff4).replace('[[clang::musttail]] return unit_0010(c, 10u, depth);','goto L_00140028;')
    ordinary = ordinary.replace('[[clang::musttail]] return unit_0010(c, 2u, depth);','goto L_00140004;')
    # Omitted named-anchor==1 continuation is trapped, never concatenated.
    ordinary = stopped(ordinary)+stopped(part('0010',0x140004,0x140064))+stopped(part('0010',0x140184,0x14021c))
    code += 'void unit_0010(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("other name anchor/style");}\n'
    code += wrap('native_named',ordinary)
    slices = tmp_path/'named-slices.cpp'
    slices.write_text(code)
    harness = (ROOT/'tests/native_widescreen_test.cpp').read_text().split('int main(',1)[0]+HARNESS
    main = tmp_path/'named-harness.cpp'
    main.write_text(harness)
    cxx = shlex.split(os.environ.get('CXX', '')) or [shutil.which('clang++')]
    assert cxx[0], 'Clang is required for the generated VU consumer'
    binary = tmp_path/'named-consumers'
    result = subprocess.run([*cxx,'-std=c++20', '-iquote', ROOT / 'tests','-O1','-Wall','-Wextra','-Werror',
        '-Wno-unused-label','-Wno-unused-parameter','-I'+str(ROOT/'native'),'-I'+str(include),
        str(ROOT/'native/at1_widescreen.cpp'),str(slices),str(main),'-o',str(binary)],capture_output=True,text=True,timeout=120)
    assert result.returncode == 0, result.stderr
    actual = subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=30)
    assert actual.returncode == 0, actual.stderr
    assert 'PASS common named balloon' in actual.stdout


AUXILIARY_PINS = {
    '0006': '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934',
    '0007': '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6',
    '000F': '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85',
    '0010': '1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7',
}

HARNESS = r'''
namespace ps2 {
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("breakpoint");}
}
void native_named(Cpu&,std::uint32_t,std::uint32_t);
void native5(Cpu&,std::uint32_t,std::uint32_t);
extern std::vector<unsigned> drawn_records;
using namespace ps2::at1_widescreen;
constexpr unsigned SP=0x1e00000,Q=0x1700000,BUF=0x1800000,P=0x4177b0,SLOT=0xc3fb98;
std::vector<std::uint8_t> saved;
void fixture(){std::memcpy(g_ram,saved.data(),saved.size());st32(Q,BUF);st32(Q+48,0);drawn_records.clear();}
Cpu cpu(){Cpu c{};c.budget=1000000;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;return c;}
std::vector<std::uint8_t> packet(){return {g_ram+BUF,g_ram+ld32(Q)};}
void compare(const std::vector<std::uint8_t>&base,const std::vector<std::uint8_t>&wide){
 check(base.size()==wide.size()&&base.size()%80==0,"packet size/native primitive count");
 if(base!=wide){for(unsigned i=0;i<base.size();++i)if(base[i]!=wide[i]){std::cerr<<"packet byte="<<i<<" expected="<<unsigned(base[i])<<" got="<<unsigned(wide[i])<<'\n';break;}}
 check(base==wide,"complete named packet X/UV/Y/Z/colour/tag mismatch");
}
Cpu named(unsigned name,unsigned tail){
 // Slot style 0 / settled / anchor 0; original name and tail producers set the
 // real template enables, widths, indices and final named origin/height.
 st8(SLOT+16,0);st8(SLOT+18,0);st16(SLOT+28,100);st8(SLOT+40,tail);st16(SLOT+42,name);
 st32(SLOT+20,180);st32(SP+16,200);st32(SP+20,54);st32(SP+32,100);st32(SP+36,200);
 st32(SP,200);st64(SP+120,0x11111110);st16(P+8*48+8,0xffff); // saved native RA; no optional text label
 auto c=cpu();c.r[17].w[0]=SLOT+16;c.r[22].w[0]=Q;
 native_named(c,0,0);return c;
}
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream input(argv[1],std::ios::binary);
 std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});load(elf);
 auto &p=session();std::string error;check(p.bind_cold_boot(elf,error),error.c_str());saved.assign(g_ram,g_ram+kRamSize);
 // The common template has nine records + a terminator. Its name graphic is
 // 116x24, not a portrait; no portrait resource occurs in this native closure.
 check(ld32(P+9*48)==0,"template terminator");
 const unsigned kinds[]{14,25,0,0,3,0,3,0,15};
 for(unsigned i=0;i<9;++i)check(ld16(P+i*48+12)==kinds[i],"common native kinds");
 std::uint64_t frame=0;
 for(unsigned name:{0u,1u,17u,165u})for(unsigned tail:{0u,1u,2u,3u,5u,7u}){
  fixture();auto base_cpu=named(name,tail);auto base=packet();auto records=drawn_records;
  check(base_cpu.pc==0x11111110,"native final continuation");
  check(ld32(P+20)==(name?78u:54u),"native name height");
  const unsigned primitives=9+(name?4:0)+((tail==2||tail==3||tail==5)?1:0);
  check(base.size()==80*primitives,"missing native body/name/tail primitive");
  // Every template record is visited exactly once, including disabled tails.
  check(records.size()==9,"native record traversal count");
  for(unsigned i=0;i<9;++i)check(records[i]==P+i*48,"native record ownership/order");
  if(name){check(ld16(P+104)==name-1&&ld32(P+64)==193,"native name index/frame width");
   check(ld16(0x40ff80+(name-1)*20+10)==116&&ld16(0x40ff80+(name-1)*20+12)==24,"name image dimensions");}
  fixture();check(p.begin_frame(++frame),"begin frame");auto wide_cpu=named(name,tail);
  compare(base,packet());check(std::memcmp(&base_cpu,&wide_cpu,sizeof(Cpu))==0,"native named CPU ABI/register/scale drift");
  auto stamp=p.finish_frame(frame);check(stamp.ui_vertices==base.size()/80*2&&stamp.aspect==DisplayAspect::hor_plus_16_9,"complete named endpoint coverage");
 }
 // Exercise every exact native name image through the real final builder, not
 // just the resource predicate; reject adjacent/sentinel/foreign stack records.
 for(unsigned i=0;i<165;++i){
  fixture();auto c=cpu();c.r[4].w[0]=Q;c.r[5].w[0]=0x40ff80+i*20;c.r[7].w[0]=(1728+123)*16;c.r[8].w[0]=(1824+187)*16;auto initial=c;
  check(ld16(c.r[5].w[0]+10)==116&&ld16(c.r[5].w[0]+12)==24,"name-table resource geometry");
  native5(c,30,0);auto base=packet();auto base_cpu=c;fixture();c=initial;p.begin_frame(++frame);native5(c,30,0);
  compare(base,packet());check(std::memcmp(&c,&base_cpu,sizeof c)==0,"name image CPU drift");p.finish_frame(frame);
 }
 p.begin_frame(++frame);
 for(unsigned bad:{0x40ff7fu,0x40ff81u,0x410c64u,0x410d68u,0x410d7cu,0x410dbcu,0x410dcfu,0x410e98u,SP,0x40fc48u})
  check(p.panel_xyz(bad,0xaabbccdd11223344ull)==0xaabbccdd11223344ull,"foreign/gap resource admitted");
 check(p.finish_frame(frame).ui_vertices==0,"foreign resources tagged UI");
 fixture();auto base_cpu=named(1,2);auto base=packet();
 p.begin_frame(++frame);p.movie_packet();fixture();auto movie_cpu=named(1,2);
 check(base==packet()&&std::memcmp(&base_cpu,&movie_cpu,sizeof base_cpu)==0,"movie double compensation");
 check(p.finish_frame(frame).aspect==DisplayAspect::native_4_3,"movie logic drift");
 std::cout<<"PASS common named balloon: actual layout/list/type14/25/0, body/name/tail packets, 165 name images, no portrait in template; no game/GS\n";
 return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''
