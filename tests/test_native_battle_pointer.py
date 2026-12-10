"""CPU-only exact-retail battle Attack transformed-consumer witnesses. No game/GPU."""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from retail_test_inputs import private_path

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = PROJECT / 'upstream/runtime'

HARNESS = r'''
#include "at1_battle_pointer.hpp"
#include "at1_battle_initiative.hpp"
#include "at1_primitive_source.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128&) {throw std::runtime_error("IO load128");}
void slow_st128(std::uint32_t,const Reg128&) {throw std::runtime_error("IO store128");}
// Exact runtime cop.cpp register16 contract, other COP2 accesses trap.
std::uint32_t cfc2(Cpu &c,std::uint32_t reg){if(reg!=16)throw std::runtime_error("COP2 read");return c.vu0.status;}
void ctc2(Cpu &c,std::uint32_t reg,std::uint32_t value){if(reg!=16)throw std::runtime_error("COP2 write");c.vu0.status=(c.vu0.status&0x3fu)|(value&0xfc0u);}
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("unexpected native breakpoint");}
bool preempt(Cpu&) {throw std::runtime_error("unexpected bounded slice preemption");}
}
using namespace ps2;
namespace bp=ps2::at1_battle_pointer;
void check(bool b,const char *m) {if(!b) throw std::runtime_error(m);}
constexpr unsigned B=0x1000000,A=B+0xdfee0,W=B+bp::ring_offset,SP=0x1f00000;
bp::Bridge bridge(bp::retail_sha256);
bp::Binding live{B,A,1,bp::Stage::command,true};
bp::Snapshot snapshot;
bp::Environment env{11,7,true,true};
auto ram(){return std::span<const std::uint8_t>(g_ram,kRamSize);}
void setter_native(Cpu&,unsigned,unsigned);void build_native(Cpu&,unsigned,unsigned);
void ring_native(Cpu&,unsigned,unsigned);void input_native(Cpu&,unsigned,unsigned);
void accepted_native(Cpu&,unsigned,unsigned);void mapping_native(Cpu&,unsigned,unsigned);
void phase_native(Cpu&,unsigned,unsigned);void project_native(Cpu&,unsigned,unsigned);
void screen_writer(Cpu&,unsigned,unsigned);
void label_native(Cpu&,unsigned,unsigned);void attack_native(Cpu&,unsigned,unsigned);
void target_stage_native(Cpu&,unsigned,unsigned);void animation_native(Cpu&,unsigned,unsigned);void animation_done_native(Cpu&,unsigned,unsigned);
int native_stage=-1,draw_x=-1,draw_y=-1;bool click_pending=false;
bp::Action clicked;
void fixture(int selected=1) {
 std::memset(g_ram+B,0,0x1b2ba0);bridge.reset();live={B,A,1,bp::Stage::command,true};env={11,7,true,true};
 st32(0x863dd0,B);st8(A+35817,1);st32(A+36,77);at1_battle_initiative::encounter.clear();at1_battle_initiative::encounter.begin(B);
 at1_battle_initiative::encounter.require(B+at1_battle_initiative::queue_offset).force(77);
 st16(W,0);st16(W+2,0);st16(W+8,100);st16(W+10,100);st8(W+12,128);st8(W+13,1);st16(W+1064,1);st16(W+1066,3);
 st16(W+1068,selected);st16(W+1070,0);st16(W+1076,0x700);st32(W+1440,3);
 st32(W+1104,360);st32(W+1108,220);st32(W+1516,128);
 int ids[3]={0,3,8};for(int i=0;i<3;++i){int id=ids[i];st16(W+1444+2*i,id);st32(W+1136+32*i,0x4a3468+id*96);st8(W+1144+32*i,3);st8(W+40+i,3);st8(A+588+id,1);st8(A+578+id,1);}
 st16(A+598,8);st16(A+606,8);st32(0xadea30,0);st32(0xadea28,0);st32(0xc26aa0,0);
 click_pending=false;native_stage=-1;
}
bp::Event event(bp::EventKind kind,double x=300,double y=190){return {kind,x,y,snapshot.frame,7};}
bp::Update update(){st32(SP-32+16,0x1d0704);return {0x2b9df4,W,SP-32};}
bp::Action activate(bp::Event e){return bridge.activate(e,snapshot,live,ram(),update(),env);}
void draw() {
 check(bridge.begin_draw(ram(),live,10,{0,0,640,448,7}),"native command draw begin");
 // Same native draw call stack as 2ba288->12ddbc->12de10->12cd90.
 constexpr unsigned ICON=SP-640,T=ICON-144;
 check(bridge.icon_enter(ram(),{0x2ba288,W,W+1120,SP,ld16(W+1068)==0?0x2ba88cu:0x2ba814u}),"actual Attack item draw identity");
 st32(T+64,0x12de68);st32(T+104,0x12ddec);st32(T+128,0x2ba488);
 float coords[4][2]={{280,160},{340,160},{280,220},{340,220}};
 for(int i=0;i<4;++i){float v[4]={coords[i][0],coords[i][1],1024,1};std::memcpy(g_ram+ICON+i*16,v,16);}
 st32(ICON+224,0);st32(ICON+208,8);st64(0xadeae0+320*8+32,0);st16(0xadeae0+320*8+16,0);
 Cpu c{};c.budget=100000;c.r[16].w[0]=ICON;c.r[18].w[0]=0x200;c.r[29].w[0]=T;
 for(int i=0;i<4;++i){c.vu0.vf[16+i]={};c.vu0.vf[16+i].f[i]=1;}
 c.vu0.vf[0].f[3]=1;
 for(int i=0;i<4;++i)c.vu0.vf[16+i].f[i]=2;
 c.vu0.vf[19].f[0]=3456;c.vu0.vf[19].f[1]=3648;c.vu0.vf[19].f[2]=0;
 project_native(c,0,0);check(c.pc==0x12de68,"projection restores original continuation");
 if(ld16(W+1068)==0){c={};c.budget=100000;c.r[4].w[0]=0x200;c.r[5].w[0]=W;c.r[29].w[0]=SP;c.r[31].w[0]=0x1cf1d0;label_native(c,0,0);check(c.pc==0x1cf1d0,"original label caller");}
 check(bridge.finish_draw(ram(),live,snapshot),"completed draw");
 check(snapshot.icons[0].valid&&snapshot.icons[0].strip[0].x==280&&snapshot.icons[0].strip[3].y==220,"actual original VU projection -> captured native sword quad");
 if(snapshot.label_valid) check(draw_x==snapshot.label.left&&draw_y==snapshot.label.top&&snapshot.label.right-draw_x==135,"actual label draw origin/extent");
}
void setter(bp::Action action,Cpu *original=nullptr){
 check(action.setter_pc==0x2baa74&&action.command_id==0,"original semantic focus setter request");
 Cpu c=original?*original:Cpu{};const Cpu saved=c;c.budget=original?c.budget:1000000;
 c.r[4].w[0]=W;c.r[5].w[0]=action.ordinal;c.r[29].w[0]=SP-256;c.r[31].w[0]=0x77777770;
 setter_native(c,0,0);check(c.pc==0x77777770,"original setter returned");
 if(original){const auto budget=c.budget;*original=saved;original->budget=budget;}
 check(ld16(W+1068)==unsigned(action.ordinal)&&ld32(W+1464)==ld32(W+1468),"original focus + native rebuild settled");
}
void primitive_drawn(const bp::PrimitiveDraw &draw){check(bridge.primitive_draw(ram(),draw),"accepted native primitive capture");}
void observe(Cpu &c,bp::Seam seam){
 if(seam==bp::Seam::label_drawn){check(bridge.label_draw(ram(),{0x2ba510,c.r[17].w[0],c.r[29].w[0],c.r[31].w[0],c.r[16].w[0]}),"actual completed label capture");return;}
 if(seam==bp::Seam::before_selector&&click_pending){
  click_pending=false;bp::Update u{0x2b9df4,c.r[16].w[0],c.r[29].w[0]};
  clicked=bridge.activate(event(bp::EventKind::primary_down),snapshot,live,ram(),u,env);setter(clicked,&c);
 }
}
unsigned pressed(Cpu &c,unsigned original){return bridge.pressed_read(ram(),live,{0x11e870,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},env,original);}
void accept(){Cpu c{};c.budget=1000000;c.r[4].w[0]=B;c.r[29].w[0]=SP+48;c.r[31].w[0]=0x77777770;accepted_native(c,0,0);check(c.pc==0x77777770,"original battle consumer returned");}
int main(int argc,char **argv){try{
 check(argc==2,"ELF path");std::ifstream f(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(f)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 screen_source::submit.store(+[](Cpu&,const screen_source::Draw &){return true;});
 bp::set_hooks({observe,pressed,nullptr,nullptr,nullptr,nullptr,nullptr,primitive_drawn});
 fixture();draw();update();
 auto pulsed=snapshot;pulsed.frame=11;pulsed.icons[0].strip[0].x+=1;
 check(bp::same_identity_surface(snapshot,pulsed)&&snapshot.icons!=pulsed.icons,"icon pulse needs immutable presented-frame lookup, not epoch churn");
 auto hover=activate(event(bp::EventKind::move));
 check(hover.kind==bp::ActionKind::focus&&hover.ordinal==0,"hover resolves the drawn Attack icon");
 setter(hover);
 check(bridge.pressed_read(ram(),live,{0x11e870,W+40,SP-48,0x2b9dfc},env,0)==0,"hover armed Attack");
 fixture();draw();update();
 auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
 clicked=activate(event(bp::EventKind::primary_down));
 check(clicked.kind==bp::ActionKind::confirm&&ld16(W+1068)==1,"bridge has no hidden focus/RAM writer");
 check(std::equal(bytes.begin(),bytes.end(),g_ram),"host action changes no guest bytes");
 check(bridge.pressed_read(ram(),live,{0x11e870,W+40,SP-48,0x2b9dfc},env,0)==0,"missing original setter refuses previous item");
 // Exact transformed direct before-selector + operand hooks, original focus setter,
 // original ring selector, real battle action mapping. Previously selected ID3.
 fixture();draw();click_pending=true;accept();
 check(ld16(A+598)==0&&ld16(A+606)==0,"original battle consumer selected Attack0, not previous command3");
 check(ld32(0xadea30)==0&&ld32(0xadea28)==0,"no scene/global accept pulse");
 check(bridge.pressed_read(ram(),live,{0x11e870,W+40,SP-48,0x2b9dfc},env,0)==0,"single-use original operand");
 // The actual command0 switch chooses original weapon attack -> target stage6.
 Cpu c{};c.budget=1000000;c.r[4].w[0]=A;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;attack_native(c,0,0);
 check(native_stage==6&&ld16(B+0x1a8000+6340)==77,"original Attack -> native targeting stage6");
 // Exact base-widget updater proves that setup countdown12 is NOT a settled
 // owner state. The bridge refuses animation until original fade/scale settle.
 fixture();st16(W,12);st16(W+2,1);st16(W+14,100);st16(W+16,100);st8(W+22,128);st8(W+12,0);
 check(!bridge.begin_draw(ram(),live,10,{0,0,640,448,7}),"opening animation refused");
 for(int i=0;i<13;++i){c={};c.budget=100000;c.r[4].w[0]=W;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;animation_native(c,0,0);check(c.pc==0x77777770,"native animation continuation");}
 check(ld16(W)==0&&ld16(W+2)==0&&ld8(W+12)==128,"original opening lifecycle settled");draw();
 auto refusal=[&](bp::Event e){update();auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);check(activate(e).kind==bp::ActionKind::none,"pointer refusal");check(std::equal(before.begin(),before.end(),g_ram),"refusal mutated guest");};
 fixture();draw();refusal(event(bp::EventKind::primary_down,50,50));
 auto e=event(bp::EventKind::primary_down);e.frame=9;refusal(e);e=event(bp::EventKind::primary_down);e.viewport_revision=8;refusal(e);
 env.now=12;check(activate(event(bp::EventKind::primary_down)).kind==bp::ActionKind::confirm,"EE age2 accepted (not EE+1 collection clock)");env.now=13;refusal(event(bp::EventKind::primary_down));env.now=11;
 env.focused=false;refusal(event(bp::EventKind::primary_down));env.focused=true;env.exclusive=false;refusal(event(bp::EventKind::primary_down));env.exclusive=true;
 live.stage=bp::Stage::target;refusal(event(bp::EventKind::primary_down));live.stage=bp::Stage::command;live.generation=2;refusal(event(bp::EventKind::primary_down));live.generation=1;
 refusal(event(bp::EventKind::primary_down,350,190));
 at1_battle_initiative::encounter.require(B+at1_battle_initiative::queue_offset).force(78);refusal(event(bp::EventKind::primary_down));
 fixture();draw();st16(W+1444,1);refusal(event(bp::EventKind::primary_down));
 fixture();draw();st8(A+578,0);refusal(event(bp::EventKind::primary_down));
 fixture();draw();st32(0xadea28,0x20);refusal(event(bp::EventKind::primary_down));check(ld16(W+1068)==1,"held gamepad wins before focus setter");
 fixture();draw();st32(0xadea30,0x2000);refusal(event(bp::EventKind::primary_down));accept();check(ld16(A+598)==3,"original keyboard/gamepad confirms its OWN selected command3 unchanged");
 fixture();draw();st8(W+13,0);refusal(event(bp::EventKind::primary_down));
 fixture();draw();st32(W+1464,1);refusal(event(bp::EventKind::primary_down));
 fixture();draw();clicked=activate(event(bp::EventKind::primary_down));setter(clicked);bridge.cancel();
 check(bridge.pressed_read(ram(),live,{0x11e870,W+40,SP-48,0x2b9dfc},env,0)==0,"cancel retires pending selector intent");refusal(event(bp::EventKind::primary_up));
 fixture();draw();clicked=activate(event(bp::EventKind::primary_down));setter(clicked);
 check(bridge.pressed_read(ram(),live,{0x11e870,W+40,SP-48,0x2bec6c},env,0)==0,"wrong shared selector caller refused");
 fixture();draw();clicked=activate(event(bp::EventKind::primary_down));setter(clicked);st32(0xadea30,0x4000);
 check(bridge.pressed_read(ram(),live,{0x11e870,W+40,SP-48,0x2b9dfc},env,0x4000)==0x4000,"native cancel wins");
 // Original native cancel goes through its unmodified consumer and does NOT
 // select Attack; return -1 continues original battle loop.
 fixture();st32(0xadea30,0x4000);accept();check(ld16(A+598)==8,"native cancel preserves prior action and remains native");
 fixture(0);st8(A+578,0);st8(W+40,1);st8(W+1144,1);st32(0xadea30,0x2000);accept();check(ld16(A+598)==8,"original disabled-confirm3 does not commit Attack");
 fixture();draw();
 constexpr unsigned ICON=SP-640,T=ICON-144;
 check(bridge.begin_draw(ram(),live,11,{0,0,640,448,7})&&bridge.icon_enter(ram(),{0x2ba288,W,W+1120,SP,0x2ba814}),"cull witness setup");
 check(!bridge.primitive_draw(ram(),{T,ICON,{}}),"native cull/partial XYZ rejected");bp::Snapshot missing{};
 check(!bridge.finish_draw(ram(),live,missing)&&!missing.frame,"no previous draw fallback");
 check(bridge.begin_draw(ram(),live,11,{0,0,640,448,7})&&bridge.icon_enter(ram(),{0x2ba288,W,W+1120,SP,0x2ba814}),"colored adapter gate setup");
 st32(0xc26aa0,W+1488);check(!bridge.primitive_draw(ram(),{T,ICON,{}}),"absent source vertices cannot certify a draw");st32(0xc26aa0,0);
 fixture(0);draw();check(snapshot.label_valid,"visible Attack label captured separately from sword");
 check(activate(event(bp::EventKind::primary_down,snapshot.label.left+1,snapshot.label.top+1)).kind==bp::ActionKind::confirm,"actual label click bound");
 bp::set_hooks({});c={};c.pc=123;c.budget=42;bp::notify(c,bp::Seam::before_selector);check(bp::scoped_read(c,17)==17&&c.pc==123&&c.budget==42,"default-inert hooks");
 std::cout<<"actual transformed VU quad/label -> original setter/rebuild -> original selector -> native Attack0 consumer -> target stage6; stale/focus/modal/owner/mapping/cancel PASS\n";
 return 0;}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
'''

def part(text, lo, hi):
    return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]

def wrap(name, body, endpoint=''):
    labels=set(re.findall(r'^(L_[0-9A-F]+):',body+endpoint,re.M))
    missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
    traps=''.join(f'{label}:throw std::runtime_error("unselected native edge {label}");\n' for label in sorted(missing))
    return f'void {name}(Cpu &c,unsigned entry,unsigned depth){{\n{body}{endpoint}throw std::runtime_error("removed native fallthrough {name}");\n{traps}}}\n'

def native_writer(source,elf,name):
    sys.path.insert(0,str(PROJECT/'tools'))
    import instrument_screen_primitive_units as native
    return native.instrument_unit(name,source[name],Path(elf).read_bytes())

BATTLE_UNITS = ('unit_0007.cpp', 'unit_0033.cpp', 'unit_0035.cpp', 'unit_0036.cpp',
                'unit_0038.cpp', 'unit_000B.cpp', 'unit_0034.cpp', 'unit_006E.cpp')


def battle_sources(elf):
    from native_compilation_fixture import compilation, emit_features
    admitted = compilation('text', elf=elf)
    files, _ = emit_features(admitted, elf, ('text', 'battle_pointer'), stages=('battle_pointer',))
    names = (*BATTLE_UNITS, 'unit_0004.cpp', 'unit_0009.cpp', 'unit_000A.cpp',
             'unit_000F.cpp', 'unit_0037.cpp', 'unit_003C.cpp', 'unit_0090.cpp')
    return {name: files[name].decode() for name in names}


def command_slices(source, elf, *, projection=None):
    u7, u6e, ub, u34 = [source[name] for name in
                        ('unit_0007.cpp', 'unit_006E.cpp', 'unit_000B.cpp', 'unit_0034.cpp')]
    if projection is not None:
        ub = projection
    u4 = native_writer(source, elf, 'unit_0004.cpp')
    u37, u0f = source['unit_0037.cpp'], source['unit_000F.cpp']
    assert hashlib.sha256(u0f.encode()).hexdigest() == '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85'
    assert hashlib.sha256(u37.encode()).hexdigest() == 'c38d595c157d2da945a30fccd6aa1144b95d3313b3d2f19e318032c1be9e837d'
    data = elf.read_bytes()
    assert int.from_bytes(data[0xa23db8-0xff000:0xa23dbc-0xff000], 'little') == 0x1dfd88
    attack = part(u37,0x1dfd28,0x1dfdc0)+part(u37,0x1dffa4,0x1dffac)
    indirect = r'\{ const std::uint32_t t = c\.r\[15\]\.w\[0\];  c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\); \}'
    attack, count = re.subn(indirect, 'if(c.r[15].w[0]!=0x1dfd88) throw std::runtime_error("unselected command");goto L_001DFD88;', attack)
    assert count == 1
    headers=r'''
void unit_0007(Cpu &c,unsigned e,unsigned d){
 if(e==135){input_native(c,0,d);return;}
 if(e==160){st16(c.r[4].w[0]+1026,c.r[5].w[0]);st16(c.r[4].w[0]+1024,c.r[6].w[0]);c.pc=c.r[31].w[0];return;} // selector dimension initialization boundary; builder then copies REAL source flags
 throw std::runtime_error("unexpected selector dependency");}
void unit_006E(Cpu &c,unsigned e,unsigned d){
 if(e==139){build_native(c,0,d);return;}if(e==210){phase_native(c,0,d);return;}
 if(e==146){ring_native(c,0,d);return;}if(e==212){mapping_native(c,0,d);return;}
 if(e==211){c.r[2].sd[0]=static_cast<std::int16_t>(ld16(c.r[4].w[0]+1068));c.pc=c.r[31].w[0];return;}
 throw std::runtime_error("unexpected ring dependency");}
void unit_0090(Cpu &c,unsigned e,unsigned){
 if(e!=165&&e!=173)throw std::runtime_error("unexpected matrix dependency");
 // Bounded matrix setup/rotation boundary; consumer phase math is original.
 if(e==165){for(unsigned i=0;i<16;++i)st32(c.r[4].w[0]+i*4,(i%5==0)?0x3f800000:0);}
 c.pc=c.r[31].w[0];}
void unit_0011(Cpu &c,unsigned e,unsigned){if(e!=309)throw std::runtime_error("sound boundary");c.pc=c.r[31].w[0];}
void unit_000F(Cpu &c,unsigned e,unsigned d){if(e==139){animation_native(c,0,d);return;}if(e==156){animation_done_native(c,0,d);return;}throw std::runtime_error("unexpected native animation edge");}
void unit_0034(Cpu &c,unsigned e,unsigned d){
 if(e==337){set32(c.r[2],A);c.pc=c.r[31].w[0];return;} // original current-turn resolver external boundary; module independently verifies actor slot/turn identity
 if(e==452){c.pc=c.r[31].w[0];return;} // native visual cleanup boundary
 if(e==153){target_stage_native(c,0,d);return;}
 throw std::runtime_error("unexpected battle endpoint");}
void unit_0039(Cpu &c,unsigned e,unsigned){if(e!=430)throw std::runtime_error("counter guard boundary");set32(c.r[2],0);c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,unsigned e,unsigned d){if(e!=151)throw std::runtime_error("projected source entry");screen_writer(c,0,d);}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("retired graphics transport");}
void unit_0003(Cpu &c,unsigned e,unsigned){if(e!=92&&e!=175&&e!=205&&e!=209&&e!=108)throw std::runtime_error("source material dependency");c.pc=c.r[31].w[0];}
void unit_0006(Cpu &c,unsigned e,unsigned){if(e!=77)throw std::runtime_error("label renderer boundary");check(c.r[5].w[0]==0x4a3978,"real frame template");draw_x=c.r[6].sw[0];draw_y=c.r[7].sw[0];c.pc=c.r[31].w[0];}
void unit_0021(Cpu &c,unsigned e,unsigned){if(e!=14)throw std::runtime_error("weapon attack resource boundary");set32(c.r[2],99);c.pc=c.r[31].w[0];}
void unit_0020(Cpu &c,unsigned e,unsigned){if(e!=302&&e!=304)throw std::runtime_error("attack descriptor boundary");set32(c.r[2],5);c.pc=c.r[31].w[0];}
void unit_0038(Cpu &c,unsigned e,unsigned){if(e!=304)throw std::runtime_error("target kind boundary");set32(c.r[2],77);c.pc=c.r[31].w[0];}
void unit_0033(Cpu &c,unsigned e,unsigned){if(e!=427)throw std::runtime_error("target loop boundary");native_stage=c.r[4].w[0];set32(c.r[2],0);c.pc=c.r[31].w[0];}
void unit_0037(Cpu &c,unsigned e,unsigned){if(e!=180)throw std::runtime_error("special target boundary");c.pc=c.r[31].w[0];}
'''
    bodies=(wrap('animation_native',part(u0f,0x13ce60,0x13d02c))+
            wrap('animation_done_native',part(u0f,0x13d1d8,0x13d268))+
            wrap('setter_native',part(u6e,0x2baa74,0x2baaa8))+
            wrap('build_native',part(u6e,0x2b9c0c,0x2b9d80))+
            wrap('phase_native',part(u6e,0x2ba9e4,0x2baa3c))+
            wrap('ring_native',part(u6e,0x2b9d80,0x2b9f0c))+
            wrap('input_native',part(u7,0x11e830,0x11e934)+part(u7,0x11efac,0x11efbc))+
            wrap('accepted_native',part(u34,0x1d06c8,0x1d0810))+
            wrap('mapping_native',part(u6e,0x2baa44,0x2baa74))+
            wrap('project_native',part(ub,0x12d0ac,0x12d158))+
            wrap('screen_writer',part(u4,0x1120b8,0x1122a8))+
            wrap('label_native',part(u6e,0x2ba4bc,0x2ba528))+
            wrap('attack_native',attack,'c.pc=0x1dffac;return;\n')+
            wrap('target_stage_native',part(u34,0x1d12a4,0x1d12e4)))
    return headers, bodies


class BattleTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run via agent-storage; AGENT_OUT_DIR required')
        work = tempfile.TemporaryDirectory(prefix='battle-', dir=os.environ['AGENT_OUT_DIR'])
        cls.addClassCleanup(work.cleanup)
        cls.out = Path(work.name)
        cls.cxx=os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx: raise unittest.SkipTest('existing C++20 compiler unavailable')
        sys.path.insert(0,str(PROJECT/'tools'))
        cls.elf=private_path('retail-files/SLPS_256.04', 'AT1_ELF')

    def test_transformed_native_chain(self):
        if self.elf is None or not self.elf.is_file():
            self.skipTest('private exact retail unavailable: NOT game/native PASS')
        source = battle_sources(self.elf)
        headers, bodies = command_slices(source, self.elf)
        harness=self.out/'battle-private.cpp';harness.write_text(HARNESS+headers+bodies)
        binary=self.out/'battle-private'
        self.run_checked([self.cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter','-Wno-misleading-indentation','-Wno-attributes',
            '-I'+str(PROJECT/'native'),'-I'+str(RUNTIME/'runtime/include'),'-I'+str(RUNTIME/'engine/include'),
            PROJECT/'native/at1_battle_pointer.cpp',harness,'-o',binary])
        print(self.run_checked([binary,self.elf]),end='')

    def test_instrumentation(self):
        if self.elf is None or not self.elf.is_file():
            self.skipTest('private exact retail unavailable')
        from native_compilation_fixture import compile_until, compile_sources
        output = self.out / 'battle-instrumented'
        compile_until(output, 'battle_pointer', elf=self.elf)
        for name in BATTLE_UNITS:
            self.run_checked([self.cxx, '-std=c++20', '-fsyntax-only', '-I'+str(PROJECT/'native'),
                              '-I'+str(RUNTIME/'runtime/include'), output/name])
        with self.assertRaisesRegex(ValueError, 'raw translation'):
            compile_sources(output, self.elf)
        print('authenticated raw compilation; direct hook syntax; repeat admission refusal PASS')

    @staticmethod
    def run_checked(args):
        p=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=120)
        if p.returncode:raise AssertionError(f'exit={p.returncode}\n{p.stdout}\n{p.stderr}')
        return p.stdout

if __name__=='__main__':unittest.main(verbosity=2)
