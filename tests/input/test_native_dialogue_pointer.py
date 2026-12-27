"""Source-bound, no game/window/GPU. Run through agent-storage.
Private slices and RAM image exist ONLY in AGENT_OUT_DIR; missing retail inputs
are explicit SKIP, never a passing native/game claim.
"""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from retail_test_inputs import private_path

PROJECT = Path(__file__).resolve().parents[2]
RUNTIME = PROJECT/'upstream/runtime'
sys.path.insert(0, str(PROJECT/'tools'))
from aot_stage import ELF_SHA256, publish
from native_input_plan import DIALOGUE_UNITS, DIALOGUE_LIFETIMES
from native_compilation_fixture import compilation, emit_features
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')

HARNESS = r'''
#include "at1_dialogue_pointer.hpp"
#include "fixtures/ram_probe.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_camera_projection.hpp"
#include "at1_presented_geometry.hpp"
#include "at1_ui_owner.hpp"
#include "desktop_pointer.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace ps2::at1_dialogue_pointer;
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("ld8");}
std::uint16_t slow_ld16(std::uint32_t){throw std::runtime_error("ld16");}
std::uint32_t slow_ld32(std::uint32_t a){throw std::runtime_error("ld32 "+std::to_string(a));}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("ld64");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("st8");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("st16");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("st32");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("st64");}
bool preempt(Cpu&){throw std::runtime_error("preempt");}
}
void native_draw(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_consumer(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_panel(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_hide_name(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_tails_off(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_no_name(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_ordinary(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_birth(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_setup(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_close(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_close_all(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_close_rank(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_close_older(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_pool_reset(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_free_other(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_free_current(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_clear_slots(ps2::Cpu&,std::uint32_t,std::uint32_t);
extern int corners[4];
extern int draw_x,draw_y,draw_w,draw_h,bg_x,bg_y,bg_w,bg_h,sounds;
void check(bool v,const char *m){if(!v)throw std::runtime_error(m);}
constexpr unsigned SLOT=base+stride*2,SP=0x1e00000,P=0x4177b0,TEXT=0x1c00000;
std::span<std::uint8_t> ram(ps2::g_ram,ps2::kRamSize);
std::vector<std::uint8_t> image;
desktop_input::PointerBridge transport;
Context ctx{SLOT,0,3,1,true};
Draw draw{0x1401e0,SLOT+16,0x58efe0,SP,102,203};
void fixture(){
 std::memcpy(ram.data(),image.data(),image.size());
 std::fill_n(ram.data()+base,2420,0);
 for(unsigned i=0;i!=5;++i)ps2::st16(base+i*stride,0xffff);
 ps2::st16(SLOT,12);ps2::st16(base+2400,2);ram[base+2410]=1;ram[base+2411]=2;
 ps2::st16(SLOT+28,100);ps2::st32(SLOT+48,100);ps2::st32(SLOT+52,200);
 ps2::st32(SLOT+64,TEXT);for(unsigned i=0;i!=8;++i){ram[TEXT+i*2]=0x82;ram[TEXT+i*2+1]=0xa0;}ram[TEXT+16]=0;ram[SLOT+64+31]=2;
 // Actual native no-name/tail setup, not an invented all-hidden template.
 ps2::Cpu shape{};shape.budget=1000000;native_hide_name(shape,0,0);
 shape.r[4].w[0]=SLOT+16;native_tails_off(shape,0,0);shape.r[14].w[0]=0;shape.r[17].w[0]=SLOT+16;native_no_name(shape,0,0);
 ps2::st32(P+16,200);ps2::st32(P+20,80);
 ps2::st32(SP+16,200);ps2::st32(SP+20,80);ps2::st32(SP+32,100);ps2::st32(SP+36,200);
 ps2::st32(0xadea30,0);sounds=0;transport.clear();transport.reset_scene_timeline(0);
}
void birth(unsigned slot=SLOT){ps2::Cpu c{};c.r[17].w[0]=slot;c.r[16].w[0]=12;native_birth(c,0,0);}
void setup(std::uint64_t frame=10){auto &b=session();b.bind_boot(retail_sha256);b.attach(&transport);birth();ctx.generation=b.native_generation(SLOT);check(ctx.generation!=0,"missing native generation");b.set_context(ctx);b.begin_frame(frame);}
void named(unsigned tail=2,unsigned name=1){
 ps2::st16(SLOT+42,name);ram[SLOT+40]=tail;
 ps2::st32(SLOT+20,180); // native speaker anchor for downward tail
 ps2::st32(SP+16,200);ps2::st32(SP+20,54);ps2::st32(SP+32,100);ps2::st32(SP+36,200);
 ps2::st32(SP,20);ps2::st32(SP+4,16);
 ps2::Cpu c{};c.budget=1000000;c.r[17].w[0]=SLOT+16;c.r[29].w[0]=SP;
 c.r[18].w[0]=SP+48;c.r[19].w[0]=SP+56;native_ordinary(c,0,0);
 draw.y=179;
}
namespace dialogue_fixture_render {
namespace pg=at1::presented_geometry;
std::uint64_t serial{};
desktop_input::GeometryReceipt image(const Snapshot &snapshot,int dx=0) {
 // The real draw observers supply this immutable completed Snapshot. Only
 // the renderer is controlled here: its completed invocation uses the same
 // Source/roster/projection contract as native rendering. No source field,
 // body extent or semantic lifetime is reconstructed from newer RAM.
 auto source=std::make_shared<pg::Source>();
 source->ticket={{snapshot.frame,snapshot.context.modal_epoch,snapshot.context.viewport_revision,
                  ++serial,std::uint32_t(ps2::at1_desktop_pointer::Owner::dialogue)},1};
 source->parts=1;source->actions_revision=serial;
 source->actions=std::make_shared<const Snapshot>(snapshot);
 const auto &r=snapshot.rect;pg::add(*source,{r.left,r.top,r.right,r.bottom});
 pg::Roster roster;roster.accept(snapshot.frame,serial,source->ticket.packet_epoch,0);
 check(roster.complete(*source),"controlled renderer lost the completed dialogue author");
 return pg::project(source,serial,snapshot.context.x_scale,dx);
}
bool acknowledge(const Snapshot &snapshot,std::uint64_t frame,
                 const desktop_input::GeometryReceipt &geometry) {
 transport.shown_scene(0,frame,{},geometry);
 return session().publish_presented(ram,snapshot,frame,geometry);
}
bool completed(std::uint64_t frame) {
 const auto *pending=session().completed();
 if(!pending)return acknowledge({},frame,{}); // successful image with no completed author
 const auto snapshot=*pending;
 return acknowledge(snapshot,frame,image(snapshot));
}
}
void present(std::uint64_t frame){
 auto &b=session();b.begin_frame(frame);
 check(b.before_draw(ram,draw)&&b.after_draw(ram,0x1401ec)&&dialogue_fixture_render::completed(frame),"present");
}
unsigned read(std::uint64_t frame=10,unsigned word=0){return session().pressed_read(ram,0x13ebcc,0xadea30,SLOT,frame,word);}
void click(int x=110,int y=220,std::uint64_t f=10,bool right=false){
 auto r=transport.click(f,(x*65536+639)/640,(y*65536+447)/448,right);
 check(r.buttons==0,"global button escaped menu transport");
}
void consumer(){ps2::Cpu c{};c.budget=1000000;c.r[15].w[0]=0xc40000;c.r[29].w[0]=SP;native_consumer(c,0,0);}
int main(int argc,char **argv){try{
 check(argc==2,"RAM image argument");std::ifstream input(argv[1],std::ios::binary);
 image.resize(ps2::kRamSize);input.read(reinterpret_cast<char*>(image.data()),image.size());check(bool(input),"RAM image");
 transport.publish_environment({true,true,false,1});fixture();setup();
 // Execute ACTUAL transformed final native geometry; hooks are inside the slice,
 // not dispatch wrappers. Original renderer endpoint is captured, not a VM result.
 ps2::Cpu c{};c.budget=1000000;c.r[17].w[0]=SLOT+16;c.r[29].w[0]=SP;c.r[13].w[0]=0x58efe0;c.r[12].w[0]=20;
 unsigned seen=0,unrelated=0;
 constexpr auto capture=ps2::kRamSize-32;
 const auto before=ram[SLOT+63];
 ps2::publish_ram_probe(SLOT+63,1,[&](std::uint8_t *out) {*out=before;++seen;});
 ps2::publish_ram_probe(capture,1,[&](std::uint8_t *out) {*out=0x5a;++unrelated;});
 native_draw(c,0,0);check(dialogue_fixture_render::completed(10),"transformed final draw hooks");
 check(seen==1 && unrelated==0,"dialogue draw did not observe just the live source data");
 check(ps2::ld8(capture)==0x5a && unrelated==1,"dialogue draw lost the unrelated GPU write");
 auto snap=*session().presented();check(snap.rect==Rect{102,203,302,283}&&draw_x==102&&draw_y==203,"actual final origin/bounds");
 // Real type-14 producer -> actual nine-patch configuration / background endpoints.
 ps2::Cpu p{};p.budget=1000000;p.r[21].w[0]=P;p.r[22].w[0]=(102+1728)*16;p.r[30].w[0]=(203+1824)*16;p.r[29].w[0]=SP;
 native_panel(p,0,0);check(draw_x==102&&draw_y==203&&draw_w==200&&draw_h==80,"real panel primitive bounds");
 check(corners[0]==102&&corners[1]==203&&corners[2]==302&&corners[3]==283,"actual ninepatch corner endpoints disagree with clickable bounds");
 check(bg_x==109&&bg_y==210&&bg_w==186&&bg_h==66,"real background offset not viewport/text extent");
 auto old=std::vector<std::uint8_t>(ram.begin(),ram.end());
 click(101,220);check(read()==0,"outside left");click(302,220);check(read()==0,"exclusive right");
 click(110,283);check(read()==0,"exclusive bottom");click(110,202);check(read()==0,"outside top");
 click(110,220,10,true);check(read()==0,"RMB");
 check(transport.click(10,65535,65535,false).buttons==0&&read()==0,"65535 endpoint divisor");
 transport.click(10,65536,1,false);check(read()==0,"invalid normalized endpoint");
 check(old==std::vector<std::uint8_t>(ram.begin(),ram.end()),"refusal mutated RAM");
 click();check(read(10,0x100)==0x2100,"inside targeted input word");
 check(ps2::ld32(0xadea30)==0&&read()==0,"global pressed word/duplicate");
 // Same actual native consumer: first click fast-forwards typing only; it must
 // not skip dialogue or fabricate success/VM result. Original ready predicate runs.
 fixture();setup();present(10);click();click();consumer();
 check(ram[SLOT+95]==8&&ram[base+2415]==0&&sounds==0,"typing edge did not preserve native fast-forward");
 check(ps2::ld32(0xadea30)==0,"native consumer polluted global word");
 consumer();check(ram[base+2415]==0,"queued second click advanced after fast-forward");
 present(11);click(110,220,11);consumer();
 check(ram[base+2415]==1&&sounds==1,"completed text did not take original progress branch");
 // Original controller input is untouched, even when click ownership was retired.
 fixture();setup();ps2::st32(0xadea30,0x4000);consumer();check(ram[SLOT+95]==8,"native controller edge suppressed");
 // Actual RAM admission/refusal families; every mutation has a fresh publication.
 auto refuse=[&](auto mutate,const char *why){fixture();setup();present(20);mutate();click(110,220,20);check(read(20,0x40)==0x40,why);};
 refuse([&]{ram[base+2410]=0;},"input disabled");
 refuse([&]{ps2::st16(base+2400,1);},"other current slot");
 refuse([&]{ps2::st16(base+stride,7);},"multi-panel unsupported");
 refuse([&]{ram[SLOT+19]=1;},"hidden text state");
 refuse([&]{ps2::st16(SLOT+28,94);},"opening animation");
 refuse([&]{ram[SLOT+18]=1;},"unsupported frame variant");
 refuse([&]{ram[SLOT+40]=8;},"unsupported tail code");
 refuse([&]{ps2::st16(SLOT+42,0xffff);},"negative name ID");
 refuse([&]{ps2::st16(SLOT+42,1);},"name flags without native name records");
 refuse([&]{ps2::st32(P+16,201);},"mutated final geometry");
 refuse([&]{ps2::st16(P+8*48+8,0);ps2::st32(P+8*48+24,TEXT+32);ps2::st16(P+8*48+12,0);},"empty label bypassed primitive kind guard");
 refuse([&]{ps2::st32(0x56e288,0x3f000000);},"render scaling");
 refuse([&]{ps2::st32(0x13ebcc,0);},"resident source word");
 refuse([&]{ps2::st32(SLOT+64,TEXT+10);},"reused source pointer");
 refuse([&]{auto changed=ctx;++changed.generation;session().set_context(changed);},"native generation");
 refuse([&]{auto changed=ctx;++changed.modal_epoch;session().set_context(changed);},"modal epoch");
 refuse([&]{auto changed=ctx;++changed.viewport_revision;session().set_context(changed);},"viewport revision");
 refuse([&]{auto changed=ctx;changed.owns_surface=false;session().set_context(changed);},"lost modal ownership");
 fixture();setup();present(30);click(110,220,30);session().begin_frame(33);
 check(read(33)==0&&session().presented(),"late physical event was accepted or retired the still-visible image");
 click(110,220,33);check(read(33)==0x2000,"fresh event on the retained image was rejected");
 fixture();setup();present(40);click(110,220,40);
 check(session().pressed_read(ram,0x13ebcc,0xadea30,SLOT+stride,40,9)==9,"wrong consumer slot");
 fixture();setup();present(50);click(110,220,50);
 check(session().pressed_read(ram,0x13ebd0,0xadea30,SLOT,50,9)==9,"wrong PC");
 check(session().pressed_read(ram,0x13ebcc,0xadea34,SLOT,50,9)==9,"wrong address");
 session().begin_frame(51);check(!dialogue_fixture_render::completed(51),"no actual draw kept surface");
 fixture();setup();present(60);click(110,220,60);
 ps2::st32(SLOT+48,101);draw.x=103;present(61);check(read(61)==0,"geometry epoch did not retire queued click");draw.x=102;
 fixture();setup();check(session().before_draw(ram,draw)&&!dialogue_fixture_render::completed(10),"pre-draw alone clickable");
 fixture();setup();session().bind_boot("wrong");check(!session().before_draw(ram,draw),"ELF digest gate");
 fixture();setup();check(!session().before_draw(std::span<const std::uint8_t>(ram.data(),100),draw),"short RAM");
 auto invalid=draw;invalid.stack=0xfffffff0;check(!session().before_draw(ram,invalid),"wrapped stack");
 // Ordinary named/tail path: original name layout shifts y -24 and grows h;
 // actual tail setup runs. The common type14 rectangle, NOT text/name/tail union,
 // remains the only coordinate target.
 fixture();setup();named();check(dialogue_fixture_render::completed(10),"actual named/tail final draw rejected");
 check(session().presented()->rect==Rect{102,179,302,257},"named body used pre-name slot origin/minimum height");
 check(ps2::ld16(P+56)==0&&ps2::ld16(P+104)==0&&ps2::ld16(P+344)==0,"native name/tail records not enabled");
 // Re-run actual type14 producer/corner endpoints at the NAMED final dimensions.
 std::fill_n(corners,2,100000);std::fill_n(corners+2,2,-100000);
 ps2::Cpu np{};np.budget=1000000;np.r[21].w[0]=P;np.r[22].w[0]=(102+1728)*16;np.r[30].w[0]=(179+1824)*16;np.r[29].w[0]=SP;
 native_panel(np,0,0);check(corners[0]==102&&corners[1]==179&&corners[2]==302&&corners[3]==257,"named native ninepatch body endpoints");
 const int tx=102+static_cast<std::int16_t>(ps2::ld16(P+7*48+4));
 const int ty=179+static_cast<std::int16_t>(ps2::ld16(P+7*48+6));
 check(tx<=180&&tx+ps2::ld16(0x410d54+10)>180&&ty<=258&&ty+ps2::ld16(0x410d54+12)>258,"outside witness not inside actual tail sprite bounds");
 click(180,258);check(read()==0,"tail-only click admitted");click(101,190);check(read()==0,"named outside body");
 click(110,220);click(110,220);consumer();
 check(ram[SLOT+95]==8&&ram[base+2415]==0,"named typing semantics changed");
 consumer();check(ram[base+2415]==0,"named queued edge advanced twice");
 present(11);click(110,220,11);consumer();check(ram[base+2415]==1&&sounds==1,"named completed native advance");
 // Every ordinary tail-table arm is executed, including actual conditional flags.
 for(unsigned tail=0;tail!=8;++tail){
  fixture();setup();named(tail);check(dialogue_fixture_render::completed(10),"ordinary tail table arm");
 }
 fixture();setup();named(2,2);check(dialogue_fixture_render::completed(10),"second ordinary native name index");
 auto named_refuse=[&](auto mutate,const char *why){fixture();setup();named();check(dialogue_fixture_render::completed(10),"named refusal setup");mutate();click(110,220);check(read(10,0x80)==0x80,why);};
 named_refuse([&]{ram[SLOT+18]=1;},"named special style admitted");
 named_refuse([&]{ps2::st16(base+stride,7);},"named other live slot admitted");
 named_refuse([&]{ps2::st16(base+2400,1);},"named wrong active slot admitted");
 named_refuse([&]{ps2::st32(P+48,0);},"named foreign decoration pointer admitted");
 named_refuse([&]{ps2::st16(P+104,1);},"named sprite index drift admitted");
 draw.y=203;
 fixture();setup();session().bind_boot(retail_sha256);session().set_context(ctx);session().begin_frame(10);
 check(!session().before_draw(ram,draw),"fabricated generation without native birth admitted");
 // Full ORIGINAL slot selection/new-text init -> birth store, not a test-made
 // generation. Same type/key selects the same slot even with identical string.
 fixture();setup();present(10);click();auto generation=ctx.generation;
 auto identical=std::vector<std::uint8_t>(ram.begin(),ram.end());
 auto new_message=[&]{ps2::Cpu n{};n.budget=1000000;n.r[29].w[0]=SP;n.r[28].w[0]=0xa7ea70;
  ram[0xa7ea70-30664]=0;n.r[4].w[0]=TEXT;n.r[5].w[0]=12;n.r[6].w[0]=0;
  n.r[10].w[0]=1;native_setup(n,0,0);};
 new_message();check(ps2::ld16(base+2400)==2&&session().native_generation(SLOT)>generation,"actual same-slot reuse did not birth");
 std::copy(identical.begin(),identical.end(),ram.begin()); // identical bytes/pointers are NOT a lifetime witness
 check(!session().presented()&&read()==0,"old click survived identical-RAM native birth");
 auto next=session().native_generation(SLOT);new_message();check(session().native_generation(SLOT)>next,"identical new text reused generation");
 ctx.generation=session().native_generation(SLOT);session().set_context(ctx);
 // Close request with no native matching slot must NOT retire another message.
 ps2::Cpu cl{};cl.budget=1000000;cl.r[4].w[0]=99;cl.r[5].w[0]=0;native_close(cl,0,0);
 check(session().native_generation(SLOT)==ctx.generation,"nonmatching close invented lifetime end");
 cl.r[4].w[0]=12;native_close(cl,0,0);check(session().native_generation(SLOT)==0&&ram[SLOT+19]==2,"actual matched close not retired");
 // Other real close writers: matching rank, older rank, and all live slots.
 for(unsigned kind=0;kind!=3;++kind){fixture();setup();ps2::Cpu close{};close.budget=1000000;
  if(kind==0){close.r[4].w[0]=0;native_close_rank(close,0,0);}
  else if(kind==1){close.r[4].w[0]=0;native_close_older(close,0,0);}
  else native_close_all(close,0,0);
  check(session().native_generation(SLOT)==0&&ram[SLOT+19]==2,"native rank/all close not retired");}
 birth();auto before_reset=session().native_generation(SLOT);ps2::Cpu reset{};reset.r[29].w[0]=SP;native_pool_reset(reset,0,0);
 check(session().native_generation(SLOT)==0,"actual pool reset");birth();check(session().native_generation(SLOT)>before_reset,"pool reset reused generation");
 // Test each exact free-store continuation with its actual Cpu base/value regs.
 for(unsigned site=0;site!=3;++site){birth();ps2::Cpu fr{};fr.budget=1000000;
  if(site==0){fr.r[16].w[0]=4;fr.r[2].w[0]=3;fr.r[21].w[0]=3;fr.r[22].w[0]=0xc40000;fr.r[17].w[0]=stride*2;fr.r[30].w[0]=0xffffffff;native_free_other(fr,0,0);}
  else if(site==1){fr.r[17].w[0]=SLOT;fr.r[20].w[0]=0xffffffff;native_free_current(fr,0,0);}
  else {fr.r[15].w[0]=SLOT;fr.r[14].w[0]=0xffffffff;fr.r[13].w[0]=4;native_clear_slots(fr,0,0);}
  check(session().native_generation(SLOT)==0&&ps2::ld16(SLOT)==0xffff,"native free did not retire");}
 check(!session().native_lifetime(ram,0x13f2e8,SLOT)&&session().native_generation(SLOT)==0,"unproved birth PC");
 // Parent mailbox must publish the exact acknowledged older completed snapshot,
 // not the newest EE frame. Pure frame progression is not a native generation.
 fixture();setup();check(session().before_draw(ram,draw)&&session().after_draw(ram,0x1401ec),"mailbox capture");
 auto submitted=*session().completed();auto submitted_geometry=dialogue_fixture_render::image(submitted);session().begin_frame(11);
 check(dialogue_fixture_render::acknowledge(submitted,11,submitted_geometry)&&session().presented()->frame==10,"older exact submitted snapshot refused");
 click(110,220,11);check(read(11)==0x2000,"ACK snapshot did not target original body");
 check(!dialogue_fixture_render::acknowledge(submitted,11,submitted_geometry)&&!session().presented(),"duplicate ACK resurrected consumed capture");
 fixture();setup();check(session().before_draw(ram,draw)&&session().after_draw(ram,0x1401ec),"stale mailbox capture");
 submitted=*session().completed();submitted_geometry=dialogue_fixture_render::image(submitted);session().begin_frame(11);birth();
 check(!dialogue_fixture_render::acknowledge(submitted,11,submitted_geometry),"old mailbox resurrected native birth");
 fixture();setup();check(session().before_draw(ram,draw)&&session().after_draw(ram,0x1401ec),"geometry mailbox capture");
 submitted=*session().completed();submitted_geometry=dialogue_fixture_render::image(submitted);session().begin_frame(11);ps2::st32(SLOT+48,101);
 check(!dialogue_fixture_render::acknowledge(submitted,11,submitted_geometry),"old mailbox resurrected moved body");
 // An obsolete ACK can arrive during draw 11 or after the draw is complete.
 for(bool sealed : {false,true}) {
  fixture();setup();
  check(session().before_draw(ram,draw)&&session().after_draw(ram,0x1401ec),"first draw");
  submitted=*session().completed();
  submitted_geometry=dialogue_fixture_render::image(submitted);
  session().begin_frame(11);
  ps2::st32(SLOT+48,101);
  auto replacement=draw;
  ++replacement.x;
  check(session().before_draw(ram,replacement),"replacement draw");
  if(sealed)check(session().after_draw(ram,0x1401ec),"replacement seal");
  check(!dialogue_fixture_render::acknowledge(submitted,11,submitted_geometry),"obsolete ACK admitted");
  if(!sealed)check(session().after_draw(ram,0x1401ec),"obsolete ACK erased staged draw");
  check(dialogue_fixture_render::completed(11),"obsolete ACK erased completed draw");
  click(110,220,11);
  check(read(11)==0x2000,"lost click on replacement image");
 }
 // A source-only ACK is never a hit-test authority. Even a well-formed receipt
 // must identify the exact submitted author and actually displayed image.
 for(unsigned fault=0;fault!=8;++fault) {
  fixture();setup();check(session().before_draw(ram,draw)&&session().after_draw(ram,0x1401ec),"receipt refusal capture");
  submitted=*session().completed();submitted_geometry=dialogue_fixture_render::image(submitted);
  if(fault==0)submitted_geometry.reset();
  else if(fault!=1) {
   auto wrong=std::make_shared<desktop_input::PresentedGeometry>(*submitted_geometry);
   if(fault==2)++wrong->identity.source;
   if(fault==3)++wrong->identity.epoch;
   if(fault==4)++wrong->identity.viewport;
   if(fault==5)wrong->identity.serial=0;
   if(fault==6)wrong->image=0;
   if(fault==7)wrong->count=2;
   submitted_geometry=std::move(wrong);
  }
  if(fault!=1)transport.shown_scene(0,10,{},submitted_geometry);
  check(!session().publish_presented(ram,submitted,10,submitted_geometry)&&!session().presented(),
        "bare/unshown/foreign dialogue receipt admitted input");
  click();check(read()==0,"refused dialogue receipt left a click surface");
 }
 // Geometry and color stay together while source ticks advance. This does not
 // extend event age: the separate frame-30 case above refuses a late click.
 fixture();setup();present(10);
 for(unsigned frame=11;frame<=18;++frame)session().begin_frame(frame);
 check(session().presented()&&session().presented()->frame==10,"retained dialogue author was retagged");
 click(110,220,18);check(read(18)==0x2000&&read(18)==0,"retained dialogue image lost its one-click action");
 // The renderer may place the completed body elsewhere without changing the
 // source snapshot. Both an old-body miss and a new-body hit must follow it.
 fixture();setup();check(session().before_draw(ram,draw)&&session().after_draw(ram,0x1401ec),"relocated receipt capture");
 submitted=*session().completed();submitted_geometry=dialogue_fixture_render::image(submitted,160);
 check(dialogue_fixture_render::acknowledge(submitted,10,submitted_geometry)&&session().presented()->rect==submitted.rect,
       "renderer placement changed the immutable source rectangle");
 click(110,220);check(read()==0,"source rectangle overrode displayed dialogue geometry");
 click(310,220);check(read()==0x2000,"displayed dialogue geometry did not own the relocated point");
 // Always-on lifetime observers may run while another modal owns the transport.
 // Once retired, this bridge must not clear that owner's surface/queued click.
 fixture();setup();present(10);session().deactivate();
 transport.publish({desktop_input::SurfaceKind::menu,999,10,false,false});
 transport.click(10,100,100,false);birth();desktop_input::PointerCommand other{};
 check(transport.take(10,999,other),"inactive lifetime observer cleared another modal owner");
 // The fixture body is deliberately away from center. The classic
 // screen X hit becomes a miss, the projected X becomes the real hit.
 for(const auto [w,h]:std::array{std::array{1280,720},std::array{1680,720},std::array{1280,800}}) {
     fixture();draw={0x1401e0,SLOT+16,0x58efe0,SP,40,203};
     ctx.x_scale=at1::camera::x_scale(at1::camera::drawable_aspect(w,h,true));
     setup();present(10);
     click(45,220);check(read()==0,"unprojected source is not the displayed body");
     const auto projected=320.+(44.-320.)*ctx.x_scale;
     click(int(std::ceil(projected)),220);check(read()==0x2000,"projects onto presented wide body");
     fixture();setup();present(10);
     auto resized=ctx;resized.x_scale=1.f;++resized.viewport_revision;session().set_context(resized);
     click(int(std::ceil(projected)),220);check(read()==0,"old chart revoked after resize");
 }
 std::cout<<"actual named/tail main-body + typing/progress + slot setup/reuse/close/free/reset PASS\n";
 std::cout<<"16:9, 21:9 and 16:10: projected dialogue click and stale chart rejection PASS\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
'''

def checked(args):
    p = subprocess.run(list(map(str,args)), text=True, capture_output=True, timeout=120)
    if p.returncode:
        raise AssertionError(f'exit={p.returncode}\n{p.stdout}\n{p.stderr}')
    return p.stdout

def part(text, lo, hi):
    return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]

def wrap(name, body):
    labels = set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
    missing = set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
    traps = ''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n' for label in sorted(missing))
    return f'void {name}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\n{body}\nreturn;\n{traps}}}\n'

ENDPOINTS='''#include "ps2/generated.hpp"
#include "at1_dialogue_pointer.hpp"
#include "at1_guest_source_ram.hpp"
#include <stdexcept>
#include <algorithm>
using namespace ps2;
void native_corners(Cpu&,std::uint32_t,std::uint32_t);
int corners[4]{100000,100000,-100000,-100000};
void native_fastforward(Cpu&,std::uint32_t,std::uint32_t);
void native_length(Cpu&,std::uint32_t,std::uint32_t);
void native_ready(Cpu&,std::uint32_t,std::uint32_t);
void native_tails(Cpu&,std::uint32_t,std::uint32_t);
void native_init(Cpu&,std::uint32_t,std::uint32_t);
void native_rank(Cpu&,std::uint32_t,std::uint32_t);
void native_countdown(Cpu&,std::uint32_t,std::uint32_t);
int draw_x=0,draw_y=0,draw_w=0,draw_h=0,bg_x=0,bg_y=0,bg_w=0,bg_h=0,sounds=0;
void unit_000C(Cpu &c,std::uint32_t e,std::uint32_t d){
 if(e==160)native_init(c,0,d);else if(e==196)native_fastforward(c,0,d);else if(e==203)native_length(c,0,d);
 else throw std::runtime_error("unexpected text edge");}
void unit_000F(Cpu &c,std::uint32_t e,std::uint32_t d){
 if(e==244)native_ready(c,0,d);else if(e==378)native_tails(c,0,d);else if(e==301)native_rank(c,0,d);
 else if(e==371)native_countdown(c,0,d);else if(e==251){c.r[2].sd[0]=-1;c.pc=c.r[31].w[0];}
 else throw std::runtime_error("unexpected dialogue edge");}
void unit_0010(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=291)throw std::runtime_error("unexpected cursor edge");c.pc=c.r[31].w[0];}
void unit_0011(Cpu &c,std::uint32_t e,std::uint32_t){if(e==309){if(c.r[4].w[0]!=21)throw std::runtime_error("sound id");++sounds;}
 else if(e!=451)throw std::runtime_error("unexpected setup sound");c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=255)throw std::runtime_error("opacity edge");c.pc=c.r[31].w[0];}
void unit_0006(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=77)throw std::runtime_error("renderer edge");draw_x=c.r[6].w[0];draw_y=c.r[7].w[0];c.pc=c.r[31].w[0];}
void unit_0003(Cpu &c,std::uint32_t,std::uint32_t){c.pc=c.r[31].w[0];}
void unit_0005(Cpu &c,std::uint32_t e,std::uint32_t){
 if(e==30){auto a=c.r[5].w[0];int x=int(c.r[7].w[0])/16-1728,y=int(c.r[8].w[0])/16-1824;
 corners[0]=std::min(corners[0],x);corners[1]=std::min(corners[1],y);
 corners[2]=std::max(corners[2],x+int(ld16(a+10)));corners[3]=std::max(corners[3],y+int(ld16(a+12)));}
 else if(e==88){bg_x=int(c.r[7].w[0])/16-1728;bg_y=int(c.r[8].w[0])/16-1824;
 bg_w=c.r[9].w[0]/16;bg_h=c.r[10].w[0]/16;}
 else throw std::runtime_error("background/corner edge");c.pc=c.r[31].w[0];}
void unit_0007(Cpu &c,std::uint32_t e,std::uint32_t d){
 unsigned a=c.r[5].w[0];if(e==185){a=c.r[4].w[0];for(unsigned i=0;i!=48;++i)st8(a+i,0);}
 else if(e==188){draw_x=int(ld32(a+4))/16-1728;draw_y=int(ld32(a+8))/16-1824;draw_w=ld32(a+12)/16;draw_h=ld32(a+16)/16;
 const auto ret=c.r[31].w[0];st32(c.r[29].w[0]+36,a);c.r[11].w[0]=a;native_corners(c,0,d);c.r[31].w[0]=ret;}
 else throw std::runtime_error("ninepatch edge");c.pc=c.r[31].w[0];}
'''

class DialogueTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage; AGENT_OUT_DIR required')
        work = tempfile.TemporaryDirectory(prefix='dialogue-', dir=os.environ['AGENT_OUT_DIR'])
        cls.addClassCleanup(work.cleanup)
        cls.out = Path(work.name)
        cls.cxx=os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx or ELF is None or GENERATED is None or not ELF.is_file() or not GENERATED.is_dir():
            raise unittest.SkipTest('private exact-retail ELF/AOT or existing C++20 compiler unavailable')
        cls.data=ELF.read_bytes()
        if hashlib.sha256(cls.data).hexdigest()!=ELF_SHA256:
            raise AssertionError('wrong private retail ELF')
        cls.source=compilation('text',elf=ELF)
        cls.generated_text = cls.out / 'dialogue-text'
        publish(cls.generated_text,cls.source.files)
        cls.transformed=cls.out/'dialogue-generated'
        cls.files,metadata=emit_features(cls.source,ELF,('fastboot','text','dialogue_pointer'))
        cls.receipt=metadata['dialogue_pointer']
        publish(cls.transformed,cls.files)

    def test_instrumenter_binding_and_preservation(self):
        changed = [path.name for path in self.transformed.iterdir()
                   if path.read_bytes() != (self.generated_text / path.name).read_bytes()]
        self.assertEqual(set(changed), set(DIALOGUE_UNITS))
        self.assertEqual(self.receipt['format'],'at1-native-plan-v1')
        sites=self.receipt['hooks']
        self.assertEqual(set(sites), {f'{pc:08X}' for pc in
            (0x1401e0,0x1401ec,0x13e8c0,0x13e90c,0x13ebcc,*[pc for pc,_ in DIALOGUE_LIFETIMES])})
        self.assertEqual(sites['0013EBCC']['event'],'load')
        self.assertEqual(sites['0013EBCC']['arguments'],['cpu','source_ram','loaded'])
        with self.assertRaises(FileExistsError):
            publish(self.transformed,self.files)
        wrong=self.out/'wrong-elf'; wrong.write_bytes(b'not retail')
        refused=self.out/'refused'
        with self.assertRaises(ValueError):
            files,_=emit_features(self.source,wrong,('fastboot','text','dialogue_pointer'))
            publish(refused,files)
        self.assertFalse(refused.exists())

    def test_actual_transformed_native_and_host_contract(self):
        # Compile complete transformed units too: a selected-slice harness alone
        # cannot certify the real generated namespace/includes/direct call sites.
        checked([self.cxx,'-std=c++20','-fsyntax-only','-I'+str(PROJECT/'native'),
                 '-I'+str(RUNTIME/'runtime/include'), '-I'+str(RUNTIME/'core/runtime/include'),'-I'+str(self.transformed),
                 self.transformed/'unit_000F.cpp',self.transformed/'unit_0010.cpp'])
        ram=bytearray(32*1024*1024)
        ram[0x100000:0x100000+9938616]=self.data[0x1000:0x1000+9938616]
        image=self.out/'dialogue-ram.bin';image.write_bytes(ram)
        f=(self.transformed/'unit_000F.cpp').read_text()
        g=(self.transformed/'unit_0010.cpp').read_text()
        text=(self.generated_text/'unit_000C.cpp').read_text()
        render=(self.generated_text/'unit_0005.cpp').read_text()
        ninepatch=(self.generated_text/'unit_0008.cpp').read_text()
        source=ENDPOINTS
        # Keep the authenticated text-stage call in the extracted draw. This
        # fixture uses original text with no replacement package installed.
        source+='''#include "at1_text_overlay.hpp"
namespace ps2::at1_text {
bool fit_dialogue_balloon(Cpu &){return false;}
}
'''
        original_f=(self.generated_text/'unit_000F.cpp').read_text()
        source+=wrap('native_birth',part(f,0x13eff8,0x13effc))
        source+=wrap('native_pool_reset',part(f,0x13e4c0,0x13e4fc))
        source+=wrap('native_setup',part(f,0x13ed88,0x13effc))
        source+=wrap('native_rank',part(f,0x13ecd8,0x13ed88))
        source+=wrap('native_countdown',part(f,0x13f684,0x13f6a4))
        source+=wrap('native_init',part(text,0x131a8c,0x131b38))
        source+=wrap('native_close',part(f,0x13f528,0x13f578))
        source+=wrap('native_close_all',part(f,0x13f644,0x13f684))
        source+=wrap('native_close_rank',part(f,0x13f578,0x13f5e0))
        source+=wrap('native_close_older',part(f,0x13f5e0,0x13f644))
        source+=wrap('native_free_other',part(f,0x13eb50,0x13eb68))
        source+=wrap('native_free_current',part(f,0x13ec28,0x13ec30))
        source+=wrap('native_clear_slots',part(f,0x13ee3c,0x13ee64)+'L_0013EF9C:return;\n')
        source+=wrap('native_hide_name',part(original_f,0x13f6e4,0x13f704))
        source+=wrap('native_tails_off',part(original_f,0x13f7bc,0x13f810))
        no_name=part(original_f,0x13ff58,0x13ffc4).replace('[[clang::musttail]] return unit_0010(c, 10u, depth);','goto L_00140028;')
        source+=wrap('native_no_name',no_name+part(g,0x140028,0x140048))
        tails=part(original_f,0x13f7bc,0x13f9e4)
        dispatch_line=next(line for line in tails.splitlines() if 'const std::uint32_t t = c.r[15].w[0]' in line)
        targets=sorted(set(struct.unpack_from('<8I',self.data,0x98a2b0-0xff000)))
        selected='switch(c.r[15].w[0]){'+''.join(f'case 0x{a:08X}:goto L_{a:08X};' for a in targets)+'default:throw std::runtime_error("tail dispatch");}'
        source+=wrap('native_tails',tails.replace(dispatch_line,selected))
        ordinary=part(original_f,0x13fea0,0x13ffc4)
        ordinary=ordinary.replace('[[clang::musttail]] return unit_0010(c, 10u, depth);','goto L_00140028;')
        # Anchor=0 ordinary name uses the common x=21 path (not the anchor=1
        # right-aligned-name branch, whose detached seam is not selected here).
        ordinary+=part(g,0x140004,0x140064)+part(g,0x140184,0x1401f4)
        source+=wrap('native_ordinary',ordinary)
        source+=wrap('native_corners',part(ninepatch,0x120e4c,0x120ef4))
        source+=wrap('native_draw',part(g,0x140188,0x1401f4))
        source+=wrap('native_consumer',part(f,0x13eb98,0x13ec40))
        source+=wrap('native_ready',part(f,0x13e480,0x13e4c0))
        source+=wrap('native_fastforward',part(text,0x132510,0x132584))
        source+=wrap('native_length',part(text,0x1326a0,0x1327f4))
        source+=wrap('native_panel',part(render,0x11700c,0x117164).replace('[[clang::musttail]] return unit_0006(c, 73u, depth);','return;'))
        slices=self.out/'dialogue-private-slices.cpp';slices.write_text(source)
        harness=self.out/'dialogue-contract.cpp';harness.write_text(HARNESS)
        binary=self.out/'dialogue-contract'
        checked([self.cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror','-pthread',
                 '-Wno-unused-label','-Wno-unused-parameter','-I'+str(PROJECT/'native'),
                 '-I'+str(RUNTIME/'host'), '-I'+str(RUNTIME/'core/host'),'-I'+str(RUNTIME/'runtime/include'), '-I'+str(RUNTIME/'core/runtime/include'),'-I'+str(PROJECT/'tests'),
                 PROJECT/'native/at1_dialogue_pointer.cpp',harness,slices,'-o',binary])
        print(checked([binary,image]),end='')

if __name__=='__main__':
    unittest.main(verbosity=2)
