"""Bounded CPU-only recipe bridge and actual private AOT consumer witnesses.
No game, Windows, GPU, user data, installs or persistent proprietary outputs.
"""
from __future__ import annotations
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import unittest

PROJECT = Path(__file__).resolve().parents[1]
SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'

HARNESS = r'''
#include "at1_recipe_pointer.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
bool preempt(Cpu&) {throw std::runtime_error("unexpected preemption in bounded slice");}
}
using namespace ps2;
namespace rp=ps2::at1_recipe_pointer;
void check(bool v,const char *s) {if(!v) throw std::runtime_error(s);}
constexpr unsigned R=0x1900000,L=R+2400,G=L+16,SP=0x1e00000,SEL=G+58;
constexpr unsigned F=R+0x28000;
rp::Bridge bridge(rp::retail_sha256);
rp::Snapshot snapshot;
auto ram() {return std::span<const std::uint8_t>(g_ram,kRamSize);}
void draw_native(Cpu&,unsigned,unsigned);
void setter_native(Cpu&,unsigned,unsigned);
void mapping_native(Cpu&,unsigned,unsigned);
void input_native(Cpu&,unsigned,unsigned);
void accept_native(Cpu&,unsigned,unsigned);
void ingredient_native(Cpu&,unsigned,unsigned);
void stage_native(Cpu&,unsigned,unsigned);
void type_native(Cpu&,unsigned,unsigned);
extern int mapped_rows,validity_gate;
extern std::vector<int> stages;
void fixture(int mode=4,int count=16,int scroll=0) {
 std::memset(g_ram+R,0,0x2f630);bridge.reset();
 check(bridge.lifetime(0x317488,R),"actual allocation seam");
 check(!bridge.binding().active,"allocation does not activate recipe");
 check(bridge.lifetime(0x312ec8,R),"actual recipe stage init seam");
 unsigned t=mode==3?0x4207b0:0x41f070,stride=mode==3?4:5,hi=mode==3?46:56;
 st16(L,0x810);st16(L+2,4);st16(L+4,mode);st16(L+6,4);st16(L+21550,count);
 st32(G,t);st32(G+12,10);st32(G+16,4);st32(G+20,stride);st32(G+24,count);
 st32(G+28,4);st32(G+32,mode);st32(G+36,L+2304);st32(G+40,6);st32(G+44,hi);
 st16(G+1082,count);st16(G+1084,1);st16(G+1088,scroll);st16(G+1090,std::min(10,count));
 st16(G+1092,scroll);st16(G+1094,0x700);st32(G+2144,scroll);
 st8(G+2185,1);st8(G+2212,128);st32(G+2228,(1728+34)*16);st32(G+2232,(1824+100)*16);
 for(int i=0;i<count;++i) {st16(L+20416+i*2,(i==scroll+1)?10:104);st16(L+21552+i*2,1);st8(SEL+i,3);}
 for(int i=0;i<10;++i) {st8(G+48+i,i==0?0:255);st16(t+(hi+i)*48+8,0);}
 st16(F+28810,104);st16(F+29984,0xffff);st16(F+29968,0);
}
void draw() {
 check(bridge.begin_draw(bridge.binding(),10,{0,0,640,448,1}),"begin draw");
 Cpu c{};c.budget=1000000;c.r[4].w[0]=0x100;c.r[5].w[0]=G;c.r[29].w[0]=SP;c.r[31].w[0]=0x14278c;
 // Surrounding original 142730->31adf4->312c48 stack chain, outside draw slice.
 st32(SP+16,0x31ae04);st32(SP+32,0x312cb8);
 mapped_rows=0;draw_native(c,0,0);
 check(snapshot.visible==std::min(10,int(ld16(G+24)-ld16(G+1092))),"captured all visible row frames");
 check(mapped_rows==snapshot.visible,"original draw used scrolled customization ordinals");
 check(snapshot.rows[1].rect.left==27&&snapshot.rows[1].rect.top==142&&snapshot.rows[1].rect.right==300&&snapshot.rows[1].rect.bottom==162,"actual post-offset native273x20 row frame");
}
rp::Event event(rp::EventKind k,int row=1) {return {k,40.0,123.0+24*row,10,1};}
rp::Action handle(rp::Event e) {return bridge.handle(e,snapshot,bridge.binding(),ram(),{0x3132e8,R});}
void setter(rp::Action a) {
 check(a.setter_pc==0x142f00&&a.widget==G,"real setter request");
 Cpu c{};c.budget=1000000;c.r[4].w[0]=G;c.r[5].w[0]=a.ordinal;c.r[29].w[0]=SP;c.r[31].w[0]=0x12345678;
 setter_native(c,0,0);check(c.pc==0x12345678,"original setter returned");
}
void mapping() {
 Cpu c{};c.budget=1000000;c.r[19].w[0]=R;c.r[15].sd[0]=static_cast<std::int16_t>(ld16(G+1088));
 mapping_native(c,0,0);
}
unsigned read(unsigned original=0) {
 constexpr unsigned S=SP-128;st32(S+32,0x31ade8);st32(S+48,0x313424);
 return bridge.pressed_read(ram(),bridge.binding(),{0x11e870,SEL,S,0x1422b0},original);
}
int main(int argc,char **argv) {try {
 check(argc==2,"ELF path");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 for(int mode:{3,4}) for(int scroll:{0,4}) {
  fixture(mode,16,scroll);draw();auto old=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
  auto a=handle(event(rp::EventKind::move));check(a.ordinal==scroll+1&&a.recipe_id==10,"coordinate->filtered ordinal->recipeID");
  check(std::equal(old.begin(),old.end(),g_ram),"bridge itself writes no guest RAM");setter(a);
  check(ld16(G+1088)==scroll+1&&ld16(G+1092)==scroll&&ld32(G+2144)==unsigned(scroll),"original setter retains scroll/cache");
  check(g_ram[G+48]==255&&g_ram[G+49]==0,"original setter refreshes highlight cache");
  mapping();check(ld16(F+28810)==10,"actual3132e8 recipe consumer, not previous104");
  auto down=handle(event(rp::EventKind::primary_down));setter(down);
  a=handle(event(rp::EventKind::primary_up));check(a.kind==rp::ActionKind::confirm,"coordinate confirm request");
  setter(a);mapping();st32(0xadea30,0x100);auto operand=read();check(operand==0x2000,"scoped original read pulse");
  check(ld32(0xadea30)==0x100&&read()==0,"no global pad modification or duplicate pulse");
  Cpu c{};c.budget=1000000;c.r[4].w[0]=SEL;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
  // Harness operand substitutes only the selected original read, not global pad.
  extern unsigned fixture_operand;fixture_operand=operand;input_native(c,0,0);
  check(c.r[2].w[0]==1&&c.pc==0x77777770,"original selector accepts clicked recipe");
  stages.clear();c.r[19].w[0]=R;accept_native(c,0,0);
  check(stages==std::vector<int>{1}&&ld16(F+28810)==10,"original accepted consumer enters ingredient stage1 with clicked ID");
 }
 fixture();draw();
 auto refusal=[&](rp::Event e) {auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);check(handle(e).kind==rp::ActionKind::none,"refusal");check(std::equal(before.begin(),before.end(),g_ram),"refusal changed RAM");};
 auto e=event(rp::EventKind::move);e.x=300;refusal(e);e=event(rp::EventKind::move);e.y=138;refusal(e);
 e=event(rp::EventKind::move);e.frame=9;refusal(e);e=event(rp::EventKind::move);e.viewport_revision=2;refusal(e);
 e=event(rp::EventKind::move);e.x=std::numeric_limits<double>::quiet_NaN();refusal(e);
 handle(event(rp::EventKind::primary_down));refusal(event(rp::EventKind::primary_up,2));
 handle(event(rp::EventKind::primary_down));st16(L+20416+2,104);refusal(event(rp::EventKind::primary_up));
 fixture();st16(L+21554,0);st8(SEL+1,1);draw();handle(event(rp::EventKind::primary_down));refusal(event(rp::EventKind::primary_up));
 extern unsigned fixture_operand;fixture_operand=0x2000;st16(G+1088,1);Cpu c{};c.budget=1000000;c.r[4].w[0]=SEL;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
 input_native(c,0,0);check(c.r[2].w[0]==3,"original eligibility bit1 refuses independently");
 fixture();draw();handle(event(rp::EventKind::primary_down));auto a=handle(event(rp::EventKind::primary_up));
 check(a.kind==rp::ActionKind::confirm&&read()==0,"missing original setter/mapping refuses confirm");
 fixture();draw();handle(event(rp::EventKind::primary_down));a=handle(event(rp::EventKind::primary_up));setter(a);mapping();
 st16(F+28810,104);check(read()==0,"wrong selected-ID consumer refuses");
 fixture();draw();st16(0x41f070+(56+1)*48+6,143);refusal(event(rp::EventKind::move));st16(0x41f070+(56+1)*48+6,42);
 // Retail hides the other highlight records with -1 and renders subframe 0.
 // A changed subframe after presentation cannot authorize a focus or a pulse.
 for(int mode:{3,4}) {
  fixture(mode);draw();const auto row=ld32(G)+(ld32(G+44)+1)*48;
  check(static_cast<std::int16_t>(ld16(row+8))==-1,"retail hid the unselected highlight");
  st16(row+8,3);
  check(handle(event(rp::EventKind::move)).kind==rp::ActionKind::none,"changed recipe subframe allowed stale focus");
  check(!bridge.cancel_input(event(rp::EventKind::cancel),snapshot,bridge.binding(),ram(),{0x3132e8,R}),
        "changed recipe subframe allowed stale cancel");
  fixture(mode);draw();handle(event(rp::EventKind::primary_down));auto click=handle(event(rp::EventKind::primary_up));
  setter(click);mapping();st16(row+8,3);
  check(read()==0,"changed recipe subframe allowed stale confirm");
  fixture(mode);draw();st8(G+2212,64);
  check(handle(event(rp::EventKind::move)).kind==rp::ActionKind::none &&
        !bridge.cancel_input(event(rp::EventKind::cancel),snapshot,bridge.binding(),ram(),{0x3132e8,R}),
        "transient recipe list retained settled input");
 }
 fixture();draw();st32(G+2228,0xffffffff);refusal(event(rp::EventKind::move));
 fixture();draw();st32(G+2144,1);refusal(event(rp::EventKind::move));
 fixture();draw();st32(L+2304,0x1234);refusal(event(rp::EventKind::move));
 fixture();draw();handle(event(rp::EventKind::primary_down));st16(L+21554,0);st8(SEL+1,1);refusal(event(rp::EventKind::primary_up));
 fixture();draw();
 auto old_generation=bridge.binding();bridge.lifetime(0x313558,R,0);check(!bridge.begin_draw(old_generation,11,{0,0,640,448,1}),"stage handoff deactivates");
 bridge.lifetime(0x312ec8,R);check(bridge.binding().generation!=old_generation.generation,"new native stage generation");bridge.lifetime(0x317490,R);check(!bridge.binding().active,"before-free retirement");
 rp::Bridge wrong("wrong");check(!wrong.lifetime(0x317488,R),"ELF binding");
 // Original ingredient descriptor lookup, type classification, count guard, status
 // and stage switch. Validity/dialog/result/UI endpoints are explicit boundaries.
 fixture();draw();handle(event(rp::EventKind::primary_down));auto click=handle(event(rp::EventKind::primary_up));setter(click);mapping();
 check(ld16(F+28810)==10&&read()==0x2000,"ingredient witness retains actual coordinate selection, no ID writer substitute");
 st8(0xd04d98+104,2);st8(0xd04d98+101,2);
 for(int quantity:{2,1,0}) {
  st8(0xd04d98+104,quantity);validity_gate=1;stages.clear();
  auto inventory=std::vector<std::uint8_t>(g_ram+0xd04d98,g_ram+0xd04d98+925);
  c={};c.budget=1000000;c.r[4].w[0]=R;c.r[29].w[0]=SP;c.r[31].w[0]=0x88888880;stage_native(c,0,0);
  check(ld16(F+29974)==unsigned(quantity>=2?2:3),"original quantity<2 status3, otherwise status2");
  check(stages==(quantity>=2?std::vector<int>{6,2}:std::vector<int>{10}),"original status2 stage6/2 vs status3 warning10");
  check(ld16(F+29984)==0xffff&&ld16(F+28810)==10,"no result fabrication, clicked recipe ID preserved");
  check(std::equal(inventory.begin(),inventory.end(),g_ram+0xd04d98),"selection/status must not consume inventory");
 }
 validity_gate=0;st8(0xd04d98+104,2);stages.clear();c={};c.budget=1000000;c.r[4].w[0]=R;c.r[29].w[0]=SP;c.r[31].w[0]=0x88888880;stage_native(c,0,0);
 check(ld16(F+29974)==3&&stages==std::vector<int>({10}),"original independent validity guard");
 // Already-owned ingredient flags bypass recursive quantity/validity requests:
 // status0 is a DIFFERENT original branch, not a renamed status2 success.
 st8(0xd26fb0+104*3,1);st8(0xd26fb0+101*3,1);stages.clear();
 c={};c.budget=1000000;c.r[4].w[0]=R;c.r[29].w[0]=SP;c.r[31].w[0]=0x88888880;stage_native(c,0,0);
 check(ld16(F+29974)==0&&stages==std::vector<int>{4},"original owned-ingredient status0 branch");
 // Exact stock recipe99 contains ingredient226 (native type7). Exercise the
 // actual shared 31aca0 pool predicate, not a fabricated availability boolean.
 st16(F+28810,99);st8(0xd26fb0+61*3,1);
 for(bool available:{false,true}) {
  st8(0xd26fb0+226*3,available?1:0);
  c={};c.budget=1000000;c.r[4].w[0]=R;c.r[29].w[0]=SP;c.r[31].w[0]=0x88888880;ingredient_native(c,0,0);
  check(ld16(F+29974)==unsigned(available?1:3),"original type7 pool status1 vs status3");
 }
 rp::set_hooks({});c={};c.pc=123;c.r[4].w[0]=456;rp::notify(c,rp::Seam::before_mapping);
 check(rp::scoped_read(c,0x1234)==0x1234&&c.pc==123&&c.r[4].w[0]==456,"uninstalled AOT hooks are inert");
 check(ld32(0xadea30)==0x100,"all probes preserve global pad");
 std::cout<<"regular/scrolled native row->setter/cache->actual selected recipe->local selector; disabled/stale/outside/lifetime; original ingredient quantity/status guards PASS\n";
 return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
'''


def part(text, lo, hi):
    return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]


def wrap(name, body, endpoint=''):
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body+endpoint, re.M))
    missing = set(re.findall(r'goto (L_[0-9A-F]+);', body))-labels
    traps = ''.join(f'{l}:throw std::runtime_error("unselected native edge {l}");\n' for l in sorted(missing))
    return f'void {name}(Cpu &c,unsigned entry,unsigned depth){{\n{body}{endpoint}{traps}}}\n'


def dynamic(body, targets):
    # Replace the AOT unit-wide tail dispatcher by an exact, bounded equivalent.
    pattern = r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}'
    replacement = '{ const auto t=c.r[15].w[0];c.pc=t;switch(t){' + ''.join(f'case 0x{t:x}:goto L_{t:08X};' for t in targets) + 'default:throw std::runtime_error("unselected indirect edge");}}'
    result, n = re.subn(pattern, lambda _: replacement, body)
    if n != 1:
        raise AssertionError('expected one original bounded indirect dispatch')
    return result


class RecipeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage; AGENT_OUT_DIR required')
        cls.out=Path(os.environ['AGENT_OUT_DIR'])
        cls.cxx=os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx:
            raise unittest.SkipTest('existing C++20 compiler unavailable')
        sys.path.insert(0,str(PROJECT/'tools'))
        import instrument_recipe_pointer_units as instrumenter
        cls.instrumenter=instrumenter
        private = Path(os.environ.get('AT1_PRIVATE_ROOT', '/unavailable-private'))
        cls.elf = Path(os.environ.get('AT1_ELF', private/'retail-files/SLPS_256.04'))
        cls.generated = Path(os.environ.get('AT1_GENERATED', private/'generated/retail-2f0a3fe2-text-ascii'))
        for key, path in (('AT1_GENERATED', cls.generated), ('AT1_ELF', cls.elf)):
            if key in os.environ and not path.exists():
                raise FileNotFoundError(f'{key} does not exist: {path}')

    def test_exact_native_chain(self):
        if not self.elf.exists() or not self.generated.exists():
            self.skipTest('private exact-retail ELF/AOT unavailable: no native/game PASS')
        data=self.elf.read_bytes();self.assertEqual(hashlib.sha256(data).hexdigest(),SHA)
        self.instrumenter.elf_binding(self.elf)
        names=['unit_0005.cpp','unit_0006.cpp','unit_0007.cpp','unit_0008.cpp','unit_0010.cpp','unit_0084.cpp','unit_0086.cpp','unit_0022.cpp','unit_0075.cpp']
        src={n:(self.generated/n).read_text() for n in names}
        # The current text transform adds a reviewed safe-area observer to this
        # otherwise unchanged unit. Reuse its exact inverse and whole-unit pin,
        # rather than accepting a raw-directory label or weakening the hash.
        spec = importlib.util.spec_from_file_location('recipe_dialogue_source', PROJECT/'tools/instrument_dialogue_pointer_units.py')
        canonical = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(canonical)
        src['unit_0010.cpp'] = canonical.original_unit('unit_0010.cpp', src['unit_0010.cpp'])
        raw_choice = src['unit_0022.cpp']
        if raw_choice.startswith(canonical.TEXT_INCLUDE):
            seam = 'L_0018BDD0:\n    if (ps2::at1_text::observe(c, 0x0018BDD0u)) return;\n    set32(c.r[29], c.r[29].w[0] - 80u);\n'
            self.assertEqual(raw_choice.count(seam), 1, 'exact EVD text observation seam')
            src['unit_0022.cpp'] = raw_choice[len(canonical.TEXT_INCLUDE):].replace(seam, 'L_0018BDD0:\n    set32(c.r[29], c.r[29].w[0] - 80u);\n', 1)
        hashes=dict(self.instrumenter.UNIT_SHA256, **{
            'unit_0006.cpp':'1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934',
            'unit_0008.cpp':'a83d52803315076f17d341923b2a6d2c9a44f2e7b81ad9cfee3adc287c77bbdc',
            'unit_0022.cpp':'e4956b2622db88969c6a1ad2d888731baecbde80428addfe9d7ee2ecbfcd4e09',
            'unit_0075.cpp':'864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6',
            'unit_0086.cpp':'025e5298d85a08606cf6e3f0328bbfc9ef2f48b95f00904ab1bab966055b3006'})
        for name,text in src.items():
            self.assertEqual(hashlib.sha256(text.encode()).hexdigest(),hashes[name],name)
        a,b,l,cr,other=src['unit_0007.cpp'],src['unit_0005.cpp'],src['unit_0010.cpp'],src['unit_0084.cpp'],src['unit_0086.cpp']
        for typ,target in ((25,0x117d6c),):
            self.assertEqual(struct.unpack_from('<I',data,0x970000-32496+typ*4-0xff000)[0],target)
        self.assertEqual(struct.unpack_from('<8I',data,0xa60000-1596-0xff000),(0x31377c,0x31377c,0x313710,0x313710,0x31377c,0x31377c,0x31377c,0x3136b0))
        # Actual source geometry prologue and type25 branch, with explicit exact
        # type-dispatch boundary. Full GS renderer is NOT run on the CPU witness.
        prologue=part(b,0x116588,0x116608).split('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A80000u);')[0]
        geometry=prologue+'if(ld16(c.r[21].w[0]+12)!=25) throw std::runtime_error("not type25");goto L_00117D6C;\n'+part(b,0x117d6c,0x117e70)
        geometry=geometry.replace('L_00117E68:\n','L_00117E68:\n check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");\n')
        drawbody=part(l,0x142338,0x142730).replace('L_00142704:\n','L_00142704:\n check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");\n')
        confirm=(part(a,0x11e830,0x11e934)+part(a,0x11efac,0x11efbc)).replace(self.instrumenter.PREFIX+self.instrumenter.READ+self.instrumenter.SUFFIX,self.instrumenter.PREFIX+'    set32(c.r[15],fixture_operand);\n'+self.instrumenter.SUFFIX)
        ingredient=dynamic(part(cr,0x31357c,0x3138b8),[0x31377c,0x313710,0x3136b0])
        header=r'''
int mapped_rows=0,validity_gate=1;unsigned fixture_operand=0;std::vector<int> stages;
void range_native(Cpu&,unsigned,unsigned);void tail_native(Cpu&,unsigned,unsigned);void geometry_native(Cpu&,unsigned,unsigned);void primitive_native(Cpu&,unsigned,unsigned);void geometry_return(Cpu&,unsigned,unsigned);
void clamp_native(Cpu&,unsigned,unsigned);void recipe_native(Cpu&,unsigned,unsigned);void count_native(Cpu&,unsigned,unsigned);void status_native(Cpu&,unsigned,unsigned);
void unit_0005(Cpu &c,unsigned e,unsigned d) {
 if(e==139) {c.pc=c.r[31].w[0];return;} // base text/icon renderer boundary
 if(e==148) {if(ld16(c.r[5].w[0]+12)==25) {geometry_native(c,0,d);return;}c.pc=c.r[31].w[0];return;}
 if(e==136) {tail_native(c,0,d);return;} // native tail includes current highlight
 if(e==144) {c.pc=c.r[31].w[0];return;} // renderer state restoration boundary
 throw std::runtime_error("unexpected draw dependency "+std::to_string(e));
}
void unit_0006(Cpu &c,unsigned e,unsigned d) {if(e!=73&&e!=76) throw std::runtime_error("geometry continuation");geometry_return(c,e,d);}
void unit_0008(Cpu &c,unsigned e,unsigned d) {if(e==269) {primitive_native(c,0,d);return;}if(e==270) {c.pc=c.r[31].w[0];return;}throw std::runtime_error("GS boundary");}
void unit_0007(Cpu &c,unsigned e,unsigned d) {
 if(e==157) {clamp_native(c,0,d);return;}
 if(e==39) {c.pc=c.r[31].w[0];return;} // original sprite visibility operation: no geometry change
 if(e==98) {check(c.r[5].w[0]==L+2304+(mapped_rows+ld32(G+2144))*4*8,"original scrolled customization pointer");++mapped_rows;c.pc=c.r[31].w[0];return;}
 throw std::runtime_error("selector/render dependency");
}
void unit_0010(Cpu &c,unsigned e,unsigned) {if(e==209||e==211) {c.pc=c.r[31].w[0];return;}throw std::runtime_error("scrollbar draw boundary");}
void unit_0011(Cpu &c,unsigned e,unsigned) {if(e!=309) throw std::runtime_error("sound boundary");c.pc=c.r[31].w[0];}
void unit_0022(Cpu &c,unsigned e,unsigned d) {if(e==91) recipe_native(c,0,d);else if(e==340) count_native(c,0,d);else throw std::runtime_error("ingredient endpoint");}
void unit_0071(Cpu &c,unsigned e,unsigned) {if(e!=308) throw std::runtime_error("recipe panel cleanup boundary");c.pc=c.r[31].w[0];}
void unit_0075(Cpu &c,unsigned e,unsigned d) {if(e==423) {type_native(c,0,d);return;}if(e==455) {set32(c.r[2],validity_gate);c.pc=c.r[31].w[0];return;}throw std::runtime_error("ingredient validity boundary");}
void unit_0076(Cpu &c,unsigned e,unsigned) {if(e!=20) throw std::runtime_error("ingredient description boundary");set32(c.r[2],0xa00000);c.pc=c.r[31].w[0];}
void unit_0086(Cpu &c,unsigned e,unsigned d) {if(e!=310) throw std::runtime_error("status endpoint");status_native(c,0,d);}
void unit_0084(Cpu &c,unsigned e,unsigned d) {if(e==478) ingredient_native(c,0,d);else if(e==498||e==503) {c.pc=c.r[31].w[0];}else throw std::runtime_error("stage cleanup boundary");}
void unit_0087(Cpu &c,unsigned e,unsigned) {if(e!=310&&e!=315&&e!=352&&e!=354&&e!=358) throw std::runtime_error("ingredient UI boundary "+std::to_string(e));c.pc=c.r[31].w[0];}
void unit_00B5(Cpu &c,unsigned e,unsigned) {if(e!=225) throw std::runtime_error("description formatter boundary");c.pc=c.r[31].w[0];}
void unit_000F(Cpu &c,unsigned e,unsigned) {if(e!=124) throw std::runtime_error("stage dialog boundary");stages.push_back(c.r[5].w[0]);set32(c.r[2],0);c.pc=c.r[31].w[0];}
'''
        bodies=(wrap('draw_native',drawbody)+wrap('range_native',part(b,0x116420,0x1164b8))+wrap('tail_native',part(b,0x1163b0,0x116420))
                +wrap('geometry_native',geometry)+wrap('geometry_return','if(entry==76) goto L_00119030;\n'+part(src['unit_0006.cpp'],0x118fe4,0x119060))
                +wrap('primitive_native',part(src['unit_0008.cpp'],0x123b90,0x123bd8))
                +wrap('setter_native',part(l,0x142f00,0x142f84))+wrap('clamp_native',part(a,0x11f31c,0x11f3d0))
                +wrap('mapping_native',part(cr,0x3132e8,0x31333c),'throw std::runtime_error("unselected mapping fallthrough");\nL_003133F0:c.pc=0x3133f0;return;\nL_003133F4:c.pc=0x3133f4;return;\nL_003133BC:c.pc=0x3133bc;return;\nL_0031333C:c.pc=0x31333c;return;\nL_0031341C:c.pc=0x31341c;return;\n')
                +wrap('input_native',confirm)+wrap('accept_native',part(cr,0x313424,0x313470),'c.pc=0x313470;return;\n')+wrap('ingredient_native',ingredient)
                +wrap('stage_native',part(cr,0x313b00,0x313d88))
                +wrap('recipe_native',part(src['unit_0022.cpp'],0x18895c,0x1889a8))
                +wrap('count_native',part(src['unit_0022.cpp'],0x18a94c,0x18a960))
                +wrap('type_native',part(src['unit_0075.cpp'],0x2d7768,0x2d77cc))
                +wrap('status_native',part(other,0x31aca0,0x31acfc)))
        if getattr(self, 'source_only', False):
            return HARNESS, header+bodies
        harness=self.out/'recipe-pointer-private.cpp';harness.write_text(HARNESS+'\n'+header+bodies)
        binary=self.out/'recipe-pointer-private'
        self.run_checked([self.cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter',
                          '-I'+str(PROJECT/'native'),'-I'+str(PROJECT/'upstream/runtime/runtime/include'),
                          PROJECT/'native/at1_recipe_pointer.cpp',harness,'-o',binary])
        print(self.run_checked([binary,self.elf]),end='')

    def test_instrumentation_binding_and_refusal(self):
        if not self.elf.exists() or not self.generated.exists():
            self.skipTest('private exact-retail ELF/AOT unavailable')
        helper=self.instrumenter
        # Standalone hooks require the original units, not the current desktop
        # text predecessor. Reuse its exact inverse; keep every whole-unit pin.
        dialogue=importlib.import_module('instrument_dialogue_pointer_units')
        standalone=self.out/'recipe-standalone-input'
        unit='unit_0010.cpp'
        shutil.copytree(self.generated,standalone,ignore=shutil.ignore_patterns(unit))
        (standalone/unit).write_text(dialogue.original_unit(unit,(self.generated/unit).read_text()))
        for name in helper.UNIT_SHA256:
            text=(standalone/name).read_text();out=helper.transform_unit(name,text)
            self.assertIn('#include "at1_recipe_pointer.hpp"',out)
            with self.assertRaises(ValueError):helper.transform_unit(name,out)
            with self.assertRaises(ValueError):helper.transform_unit(name,text+'\n')
        output=self.out/'recipe-instrumented'
        receipt=helper.instrument(standalone,output,self.elf)
        self.assertTrue(receipt['default_inert']);self.assertTrue(receipt['original_setter_adapter_required'])
        for name, sha in receipt['output'].items():
            self.assertEqual(hashlib.sha256((output/name).read_bytes()).hexdigest(),sha)
        for name in helper.UNIT_SHA256:
            self.run_checked([self.cxx,'-std=c++20','-fsyntax-only','-I'+str(PROJECT/'native'),
                              '-I'+str(PROJECT/'upstream/runtime/runtime/include'),output/name])
        with self.assertRaises(ValueError):helper.instrument(standalone,output,self.elf)
        self.assertEqual(hashlib.sha256(self.elf.read_bytes()).hexdigest(),SHA)
        print('exact ELF/full-unit bindings; fresh output readback; drift/reinstrumentation refused PASS')

    @staticmethod
    def run_checked(args):
        p=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=120)
        if p.returncode:
            raise AssertionError(f'exit={p.returncode}\n{p.stdout}\n{p.stderr}')
        return p.stdout


if __name__=='__main__':
    unittest.main(verbosity=2)

