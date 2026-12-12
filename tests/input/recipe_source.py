"""Retail Recipe CPU state, instruction slices and controlled renderer endpoints."""
import hashlib
from pathlib import Path
import re
import struct

from items_list_sources import list_render_bodies, part, wrap

PROJECT = Path(__file__).resolve().parents[2]
SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'

RUNTIME = r'''
#include "at1_recipe_pointer.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include "retail_ee_ram.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
bool preempt(Cpu&) {throw std::runtime_error("unexpected preemption in bounded slice");}
}
'''

RECIPE_STATE = r'''using namespace ps2;
namespace rp=ps2::at1_recipe_pointer;
void check(bool v,const char *s) {if(!v) throw std::runtime_error(s);}
constexpr unsigned R=0x1900000,L=R+2400,G=L+16,SP=0x1e00000,SEL=G+58;
constexpr unsigned list_return=0x312cb8;
#include "input/list_selector_fixture.hpp"
void seed_recipe(int mode=4,int count=16,int scroll=0) {
 std::memset(g_ram+R,0,0x2f630);bridge.reset();
 check(bridge.lifetime(0x317488,R),"actual allocation seam");
 check(!bridge.binding().active,"allocation does not activate recipe");
 check(bridge.lifetime(0x312ec8,R),"actual recipe stage init seam");
 seed_list(mode,count,scroll);
}
rp::Action handle(rp::Event e) {return bridge.handle(e,snapshot,bridge.binding(),ram(),{0x3132e8,R});}
void mapping() {
 Cpu c{};c.budget=1000000;c.r[19].w[0]=R;c.r[15].sd[0]=static_cast<std::int16_t>(ld16(G+1088));
 mapping_native(c,0,0);
}
unsigned read(unsigned original=0) {
 constexpr unsigned S=SP-128;st32(S+32,0x31ade8);st32(S+48,0x313424);
 return bridge.pressed_read(ram(),bridge.binding(),{0x11e870,SEL,S,0x1422b0},original);
}
'''

STANDALONE_CASES = r'''int main(int argc,char **argv) {try {
 check(argc==2,"ELF path");fixture::load_retail_ram(argv[1]);
 for(int mode:{3,4}) for(int scroll:{0,4}) {
  seed_recipe(mode,16,scroll);draw();auto old=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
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
 seed_recipe();draw();
 auto refusal=[&](rp::Event e) {auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);check(handle(e).kind==rp::ActionKind::none,"refusal");check(std::equal(before.begin(),before.end(),g_ram),"refusal changed RAM");};
 auto e=event(rp::EventKind::move);e.x=300;refusal(e);e=event(rp::EventKind::move);e.y=138;refusal(e);
 e=event(rp::EventKind::move);e.frame=9;refusal(e);e=event(rp::EventKind::move);e.viewport_revision=2;refusal(e);
 e=event(rp::EventKind::move);e.x=std::numeric_limits<double>::quiet_NaN();refusal(e);
 handle(event(rp::EventKind::primary_down));refusal(event(rp::EventKind::primary_up,2));
 handle(event(rp::EventKind::primary_down));st16(L+20416+2,104);refusal(event(rp::EventKind::primary_up));
 seed_recipe();st16(L+21554,0);st8(SEL+1,1);draw();handle(event(rp::EventKind::primary_down));refusal(event(rp::EventKind::primary_up));
 extern unsigned fixture_operand;fixture_operand=0x2000;st16(G+1088,1);Cpu c{};c.budget=1000000;c.r[4].w[0]=SEL;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
 input_native(c,0,0);check(c.r[2].w[0]==3,"original eligibility bit1 refuses independently");
 seed_recipe();draw();handle(event(rp::EventKind::primary_down));auto a=handle(event(rp::EventKind::primary_up));
 check(a.kind==rp::ActionKind::confirm&&read()==0,"missing original setter/mapping refuses confirm");
 seed_recipe();draw();handle(event(rp::EventKind::primary_down));a=handle(event(rp::EventKind::primary_up));setter(a);mapping();
 st16(F+28810,104);check(read()==0,"wrong selected-ID consumer refuses");
 seed_recipe();draw();st16(0x41f070+(56+1)*48+6,143);refusal(event(rp::EventKind::move));st16(0x41f070+(56+1)*48+6,42);
 // Retail hides the other highlight records with -1 and renders subframe 0.
 // A changed subframe after presentation cannot authorize a focus or a pulse.
 for(int mode:{3,4}) {
  seed_recipe(mode);draw();const auto row=ld32(G)+(ld32(G+44)+1)*48;
  check(static_cast<std::int16_t>(ld16(row+8))==-1,"retail hid the unselected highlight");
  st16(row+8,3);
  check(handle(event(rp::EventKind::move)).kind==rp::ActionKind::none,"changed recipe subframe allowed stale focus");
  check(!bridge.cancel_input(event(rp::EventKind::cancel),snapshot,bridge.binding(),ram(),{0x3132e8,R}),
        "changed recipe subframe allowed stale cancel");
  seed_recipe(mode);draw();handle(event(rp::EventKind::primary_down));auto click=handle(event(rp::EventKind::primary_up));
  setter(click);mapping();st16(row+8,3);
  check(read()==0,"changed recipe subframe allowed stale confirm");
  seed_recipe(mode);draw();st8(G+2212,64);
  check(handle(event(rp::EventKind::move)).kind==rp::ActionKind::none &&
        !bridge.cancel_input(event(rp::EventKind::cancel),snapshot,bridge.binding(),ram(),{0x3132e8,R}),
        "transient recipe list retained settled input");
 }
 seed_recipe();draw();st32(G+2228,0xffffffff);refusal(event(rp::EventKind::move));
 seed_recipe();draw();st32(G+2144,1);refusal(event(rp::EventKind::move));
 seed_recipe();draw();st32(L+2304,0x1234);refusal(event(rp::EventKind::move));
 seed_recipe();draw();handle(event(rp::EventKind::primary_down));st16(L+21554,0);st8(SEL+1,1);refusal(event(rp::EventKind::primary_up));
 seed_recipe();draw();
 auto old_generation=bridge.binding();bridge.lifetime(0x313558,R,0);check(!bridge.begin_draw(old_generation,11,{0,0,640,448,1}),"stage handoff deactivates");
 bridge.lifetime(0x312ec8,R);check(bridge.binding().generation!=old_generation.generation,"new native stage generation");bridge.lifetime(0x317490,R);check(!bridge.binding().active,"before-free retirement");
 rp::Bridge wrong("wrong");check(!wrong.lifetime(0x317488,R),"ELF binding");
 // Original ingredient descriptor lookup, type classification, count guard, status
 // and stage switch. Validity/dialog/result/UI endpoints are explicit boundaries.
 seed_recipe();draw();handle(event(rp::EventKind::primary_down));auto click=handle(event(rp::EventKind::primary_up));setter(click);mapping();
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
 check(ld32(0xadea30)==0x100,"all probes preserve global pad");
 std::cout<<"regular/scrolled native row->setter/cache->actual selected recipe->local selector; disabled/stale/outside/lifetime; original ingredient quantity/status guards PASS\n";
 return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
'''

def dynamic(body, targets):
    # Replace the AOT unit-wide tail dispatcher by an exact, bounded equivalent.
    pattern = r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}'
    replacement = '{ const auto t=c.r[15].w[0];c.pc=t;switch(t){' + ''.join(f'case 0x{t:x}:goto L_{t:08X};' for t in targets) + 'default:throw std::runtime_error("unselected indirect edge");}}'
    result, n = re.subn(pattern, lambda _: replacement, body)
    if n != 1:
        raise AssertionError('expected one original bounded indirect dispatch')
    return result

def confirm_operand(body, expression):
    original = ('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);\n'
                '    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n'
                '    c.r[15].d[0] = c.r[15].d[0] & 8192ull;\n')
    assert body.count(original) == 1
    return body.replace(original, original.replace('ld32((c.r[15].w[0] - 5584u))', expression))


def retail_recipe_bodies(generated: Path, elf: Path) -> str:
    data = elf.read_bytes()
    assert hashlib.sha256(data).hexdigest() == SHA
    units=('0005','0006','0007','0008','0010','0084','0086','0022','0075')
    from native_compilation_fixture import compilation
    admitted = compilation('text', raw=generated, elf=elf)
    src = {unit: admitted.original[f'unit_{unit}.cpp'].decode() for unit in units}
    a,cr,other=src['0007'],src['0084'],src['0086']
    assert struct.unpack_from('<I',data,0x970000-32496+25*4-0xff000)[0] == 0x117d6c
    assert struct.unpack_from('<8I',data,0xa60000-1596-0xff000) == (0x31377c,0x31377c,0x313710,0x313710,0x31377c,0x31377c,0x31377c,0x3136b0)
    confirm=confirm_operand(part(a,0x11e830,0x11e934)+part(a,0x11efac,0x11efbc),'fixture_operand')
    ingredient=dynamic(part(cr,0x31357c,0x3138b8),[0x31377c,0x313710,0x3136b0])
    header=(PROJECT / 'tests/items_source_endpoints.hpp').read_text() + r'''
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
    bodies=(list_render_bodies(src)
            +wrap('mapping_native',part(cr,0x3132e8,0x31333c),'throw std::runtime_error("unselected mapping fallthrough");\nL_003133F0:c.pc=0x3133f0;return;\nL_003133F4:c.pc=0x3133f4;return;\nL_003133BC:c.pc=0x3133bc;return;\nL_0031333C:c.pc=0x31333c;return;\nL_0031341C:c.pc=0x31341c;return;\n')
            +wrap('input_native',confirm)+wrap('accept_native',part(cr,0x313424,0x313470),'c.pc=0x313470;return;\n')+wrap('ingredient_native',ingredient)
            +wrap('stage_native',part(cr,0x313b00,0x313d88))
            +wrap('recipe_native',part(src['0022'],0x18895c,0x1889a8))
            +wrap('count_native',part(src['0022'],0x18a94c,0x18a960))
            +wrap('type_native',part(src['0075'],0x2d7768,0x2d77cc))
            +wrap('status_native',part(other,0x31aca0,0x31acfc)))
    return header + bodies


def desktop_program(bodies: str, *, wide_packets=False) -> str:
    from items_kernel_sources import controlled_geometry
    before, after = (PROJECT / 'tests/input/recipe_desktop_fixture.cpp').read_text().split('// REUSED FIXTURE HERE')
    includes = '\n'.join((
        '#include "desktop_pointer.hpp"', '#include "input/desktop/coordinator.hpp"',
        '#include AT1_KERNEL_CPP', '#include "ps2/generated.hpp"',
        '#include <iostream>', '#include <cstring>', '#include <vector>', '#include <thread>',
    )) + '\n'
    if wide_packets:
        includes = '#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n' + includes
    return controlled_geometry(includes + before + RECIPE_STATE + bodies + after,
                               wide_geometry='true' if wide_packets else 'false')
