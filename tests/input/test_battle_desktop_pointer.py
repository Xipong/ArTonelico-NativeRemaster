"""Production battle integration witnesses: bare transport and SDL dummy-video.
Private AOT slices stay in agent-storage; no full game, OS desktop or GPU.
"""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
from items_kernel_sources import DESKTOP_PREAMBLE
import shlex
import shutil
from unittest import SkipTest
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, run_native
import sys
import pytest
from retail_test_inputs import private_path

from sdl_host_build import sdl_flags, source_function
from native_input_link_profiles import PC_DESKTOP_LINK_MODULES

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT/'upstream/runtime'  # Compile the coordinator against the headers shipped with it.
sys.path.insert(0, str(ROOT/'tools'))
import test_native_battle_pointer as fixture
from native_compilation_fixture import compilation


HARNESS = r'''
#include "at1_input_prompts.hpp"
#include "fixtures/ram_probe.hpp"
#include <map>
namespace dp=ps2::at1_desktop_pointer;
auto &co=dp::session();auto &transport=desktop_input::pointer_bridge();
constexpr unsigned TARGET=B+bp::target_offset,ENEMY1=A+35904,ENEMY2=A+71808;
unsigned target_setters=0;
namespace ps2 {
void dispatch(Cpu &c,std::uint32_t,unsigned depth){
 ++dispatch_count;
 if(dispatch_mode==1){c.pc|=kUnwind;return;}
 if(dispatch_mode==2){++kernel::current()->wait_id;}
 if(dispatch_mode==3){c.budget-=kernel::battle_pointer_setter_budget+1;c.pc=c.r[31].w[0];return;}
 if(dispatch_mode==4){st16(W+1068,0);throw std::runtime_error("controlled partial dispatch");}
 check(c.pc==0x2baa74,"only allowlisted original battle setter dispatched");setter_native(c,0,depth);
}
}
void target_input_native(Cpu&,unsigned,unsigned);void target_query_native(Cpu&,unsigned,unsigned);
void target_commit_native(Cpu&,unsigned,unsigned);void target_accept_native(Cpu&,unsigned,unsigned);
bool refuse_sword_producer=false;
void (*after_observe)(Cpu&,bp::Seam)=nullptr;
void colored_project_native(Cpu&,unsigned,unsigned);
unsigned draw_reads=0;
unsigned observed_stack=0;
dp::Coordinator::SourceRam draw_ram(unsigned stack) {
 observed_stack=stack;
 return {g_ram,kRamSize,+[](std::uint32_t at,std::size_t size){
  check(at>=observed_stack && std::uint64_t(at)+size<=std::uint64_t(observed_stack)+784,
        "battle draw observed RAM outside the source stack");
  ++draw_reads;
 }};
}
void primitive_drawn(const bp::PrimitiveDraw &draw){if(!refuse_sword_producer)co.battle_primitive_draw(draw,draw_ram(draw.stack));}
std::vector<screen_source::Draw> source_draws;
void observe(Cpu &c,bp::Seam seam){
 co.battle_observe(c,seam,dp::Coordinator::SourceRam{g_ram,kRamSize,+[](std::uint32_t at,std::size_t count){
  check(at!=0 || count!=kRamSize,"battle lifecycle observed the entire guest RAM");
 }});
 if(after_observe)after_observe(c,seam);
}
unsigned checked_guest_selector(Cpu &c,unsigned original,bool cancel){
 constexpr auto unrelated=kRamSize-32;
 bool completed=false;
 publish_ram_probe(unrelated,1,[&](std::uint8_t *guest){*guest=0x6a;completed=true;});
 const auto operand=co.selector_pressed(c,ps2::writable_guest_source_ram(),original,cancel);
 const bool joined=completed;
 ram_observe(unrelated,1);
 check(!joined&&completed,"battle selector joined an unrelated deferred RAM write");
 return operand;
}
unsigned pressed(Cpu &c,unsigned original){return checked_guest_selector(c,original,false);}
void setup_cpu(){
 using namespace ps2::kernel;
 stopped=false;pending_hw=dispatch_mode=0;
 g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();
 g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=SP-0x10000;t.stack_size=0x20000;
 g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();
 std::memset(&g_cpu,0x5a,sizeof g_cpu);
 g_cpu.r[16].sd[0]=W;g_cpu.r[18].sd[0]=B;g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.r[29].sd[0]=SP-32;
 g_cpu.r[31].sd[0]=0x2b9da8;g_cpu.pc=0x2b9da8;g_cpu.cop0[12]=0x70010c01;
 g_cpu.budget=kernel::battle_pointer_setter_budget;
 st32(SP-16,0x1d0704);st32(SP+32,0x1cf874);st32(SP+88,0x1e1214);
}
void birth(bool admitted=true){
 fixture();setup_cpu();
 Cpu c{};c.r[4].w[0]=B;c.r[16].w[0]=B;c.r[17].w[0]=4;c.r[31].w[0]=0x1cf830;c.r[29].w[0]=SP+48;
 bp::notify(c,bp::Seam::command_enter);
 check(!co.battle_binding().active,"entry alone adopted battle allocation");
 c.r[29].w[0]=SP-48;c.r[19].w[0]=B;c.r[18].w[0]=A;st32(SP+40,0x1cf830);
 bp::notify(c,bp::Seam::command_ready);
 check((co.owner()==dp::Owner::battle&&co.battle_binding().active)==admitted,"actual stage4 entry/ready ledger");
}
void render_sword(int offset=0,bool finish=true,int ordinal=0,int origin_move=0,bool colored=false,
                  const std::function<void()> &after_begin={}){
 screen_source::submit.store(+[](Cpu&,const screen_source::Draw &draw){source_draws.push_back(draw);return true;});
 Cpu c{};c.r[5].w[0]=W;bp::notify(c,bp::Seam::draw_begin);
 if(after_begin)after_begin();
 st32(W+1104,ld32(W+1104)+origin_move); // original renderer updates origin before the icon loop
 c.r[6].w[0]=W+1120+32*ordinal;c.r[29].w[0]=SP;c.r[31].w[0]=ld16(W+1068)==ordinal?0x2ba88c:0x2ba814;
 bp::notify(c,bp::Seam::icon_enter);
 constexpr unsigned ICON=SP-640,T=ICON-144;
 st32(T+64,0x12de68);st32(T+104,0x12ddec);st32(T+128,0x2ba488);
 float coords[4][2]={{280,160},{340,160},{280,220},{340,220}};
 for(int i=0;i<4;++i){float v[4]={coords[i][0]+offset,coords[i][1],1024,1};std::memcpy(g_ram+ICON+i*16,v,16);}
 st32(ICON+208,8);st32(ICON+224,0);st64(0xadeae0+320*8+32,0);st16(0xadeae0+320*8+16,0);source_draws.clear();
 constexpr unsigned PACKET=0x500c00;
 st32(0x200,PACKET);st32(0x200+48,0);
 st32(0xadeae0,0);st32(0xadeaf0,0); // stable material boundary, no packet flush
 c={};c.budget=100000;c.r[16].w[0]=ICON;c.r[18].w[0]=0x200;c.r[29].w[0]=T;
 for(int i=0;i<4;++i)c.vu0.vf[16+i].f[i]=2;
 c.vu0.vf[0].f[3]=1;c.vu0.vf[19].f[0]=3456;c.vu0.vf[19].f[1]=3648;
 if(colored){
  st32(0xc26aa0,W+1488);c.r[4].w[0]=0x200;c.r[5].w[0]=ICON;c.r[29].w[0]=T+80;c.r[31].w[0]=0x12de68;
  colored_project_native(c,0,0);st32(0xc26aa0,0);
 }else project_native(c,0,0);
 check(c.pc==0x12de68,"original projection continuation");
 check(source_draws.size()==1 && source_draws[0].count==4,"native sword source draw");
 for(unsigned i=0;i<4;++i)
  check(source_draws[0].vertices[i].x==ld32(ICON+144+16*i) && source_draws[0].vertices[i].y==ld32(ICON+148+16*i),
        "accepted source quad contains exact hit-test vertices");
 bp::notify(c,bp::Seam::draw_end); // deliberately NOT a collection seal
 if(finish){c={};c.budget=100000;c.r[4].w[0]=0x200;c.r[5].w[0]=W;c.r[29].w[0]=SP;c.r[31].w[0]=0x1cf1d0;label_native(c,0,0);}
}
std::map<std::uint64_t,ps2::BattleReceipt> sealed;
std::uint64_t post_picture(bool source_matches=true,unsigned playout_ticks=0){
 ++tick;sealed[tick]=co.on_frame_submitted(ram(),tick,source_matches,playout_ticks);
 co.frame_boundary(ram()); // native_pointer_submitted() before the renderer posts kPresent
 return tick;
}
bool present_result(std::uint64_t picture,bool success,bool viewport_matches=true,unsigned playout_ticks=0){
 bool ok=false;std::thread render([&]{
  if(success)transport.shown_scene(0,picture,{},{},viewport_matches?playout_ticks:0);
  auto packet=sealed.extract(picture);
  ok=co.on_frame_presented(picture,success,viewport_matches,0,{},packet.empty() ? ps2::BattleReceipt{} : std::move(packet.mapped()));
 });render.join();
 return ok;
}
void submit(bool success=true,bool viewport_matches=true,bool source_matches=true,unsigned playout_ticks=0){
 const auto picture=post_picture(source_matches,playout_ticks);
 tick+=playout_ticks;
 check(present_result(picture,success,viewport_matches,playout_ticks),"matching submitted render ACK");
 co.frame_boundary(ram());
}
void present(int offset=0){render_sword(offset);submit();}
auto click(int x=300,int y=190){return transport.click(tick,(x*65536+639)/640,(y*65536+447)/448,false);}
void accept(unsigned pad=0){
 setup_cpu();st32(0xadea30,pad);g_cpu.budget=1000000;g_cpu.r[4].w[0]=B;g_cpu.r[29].w[0]=SP+48;g_cpu.r[31].w[0]=0x1cf874;
 accepted_native(g_cpu,0,0);check(g_cpu.pc==0x1cf874,"original command evaluation continuation");
 check(ld32(0xadea30)==pad,"scene/global pad mutation");
}
void battle_picture_retirement_proof(){
 // The next actual sword packet is at disjoint coordinates. A failed Present
 // keeps the displayed image; an invalid successful replacement retires it.
 // Neither callback may abort a later draw or consume its matching ACK.
 std::string broken;
 for(const auto *mode:{"drawing","sealed","pending","no_geometry","late","wrong_source","wrong_epoch"}){
  const std::string_view seam=mode;
  birth();present();const auto live=co.battle_binding();
  const auto old_click=click();
  check(old_click.owned,"precondition: successful old image with queued click");
  render_sword(0,seam!="no_geometry");const auto old=post_picture();
  // A late successful ACK without its exact scene cannot prove geometry.
  std::uint64_t skipped[2]{};
  if(seam=="late"){sealed.erase(old);for(auto &id:skipped){render_sword();id=post_picture();}}
  if(seam=="wrong_source"||seam=="wrong_epoch"){
   auto bad=std::make_shared<bp::Snapshot>(*sealed.at(old));
   if(seam=="wrong_source")++bad->frame;else ++bad->owner_epoch;
   sealed[old]=std::move(bad);
  }
  const bool failed=seam=="drawing"||seam=="sealed"||seam=="pending";
  const auto report_old=[&]{check(present_result(old,!failed),"old exact submission recognized");};
  render_sword(130,true,0,0,false,[&]{if(seam=="drawing")report_old();});
  if(seam!="drawing"&&seam!="pending")report_old();
  const auto next=post_picture();
  if(seam=="pending"){report_old();co.frame_boundary(ram());}
  check(co.battle_binding()==live,"picture rejection changed stage/actor identity");
  if(failed){
   desktop_input::PointerCommand pending{};
   check(transport.take(tick,old_click.generation,pending),"failed Present discarded the displayed image's click");
   check(pending.action==desktop_input::PointerAction::activate&&pending.presented_frame==old-1,
         "failed Present substituted an unshown image for the queued click");
  }else check(!click(440).owned,"invalid successful replacement retained its input surface");
  click(440);
  const auto before=dispatch_count;accept();
  check(dispatch_count==before&&ld16(A+598)==8,"unshown or invalid geometry accepted a sword action");
  if(seam=="late")for(auto id:skipped)(void)present_result(id,false);
  if(!present_result(next,true)){broken+=std::string(mode)+":next_ACK_lost ";continue;}
  co.frame_boundary(ram());
  // Prior geometry must not win even after a new real successful ACK.
  const auto surface=click();accept();
  check(dispatch_count==before&&ld16(A+598)==8,"successful replacement reused superseded sword geometry");
  if(!surface.generation||!click(440).generation){broken+=std::string(mode)+":next_surface_lost ";continue;}
  accept();
  check(dispatch_count==before+1&&ld16(A+598)==0&&ld16(A+606)==0,"replacement did not consume its exact sword in the original selector");
 }
 if(!broken.empty())throw std::runtime_error("battle picture rejection poisoned newer source: "+broken);
 std::cout<<"battle picture retirement: open/sealed/pending preserved; invalid/stale ACKs refused PASS\n";
}
namespace tp=ps2::at1_battle_targets;
auto &target_plan(){return tp::encounter.require(TARGET);}
bool count_target_focus(Cpu &c,unsigned pc,unsigned address,int id){
 if(!kernel::set_battle_target_pointer_focus(c,pc,address,id))return false;
 ++target_setters;
 return true;
}
void target_list(int count,bool reverse,int selected=0){
 tp::encounter.clear();tp::begin(B);
 st16(B+tp::combatant_count,count+1);
 for(int i=0;i<count;++i){
  const unsigned a=A+35904*(i+1), id=201+i;
  st32(a+32,1);st32(a+36,id);st8(a+8,1);st8(a+35817,1);st8(a+35792,1);st8(a+35793,1);
  st32(a+512,std::bit_cast<unsigned>(float(i)));st32(a+520,std::bit_cast<unsigned>(float(reverse?i:-i)));
 }
 tp::build(TARGET,0,A);target_plan().focus(201+selected);
}
void target_birth(){
 birth();st16(A+598,0);st16(A+606,0);st16(B+0x1a8000+6340,0);st16(B+0x1a8000+6342,0);
 target_list(2,true);
 Cpu c{};c.r[4].w[0]=B;c.r[16].w[0]=B;c.r[17].w[0]=6;c.r[31].w[0]=0x1cf830;c.r[29].w[0]=SP+48;st32(SP+88,0x1d12d8);
 bp::notify(c,bp::Seam::target_enter);check(!co.battle_binding().active,"target entry adopted without setup completion");
 c.r[18].w[0]=B;c.r[29].w[0]=SP;st32(SP+40,0x1cf830);bp::notify(c,bp::Seam::target_ready);
 check(co.owner()==dp::Owner::battle&&co.battle_binding().stage==bp::Stage::target&&co.battle_binding().active,"target native lifetime");
}
void battle_body_drawn(const bp::BodyDraw &draw){co.battle_body_draw(draw,draw_ram(draw.stack));}
void target_part(int offset,bool scratch,unsigned triangles,unsigned actor){
 Cpu c{};c.r[5].w[0]=actor;c.r[29].w[0]=SP;bp::notify(c,bp::Seam::body_enter);
 c.r[5].w[0]=actor+28064;c.r[29].w[0]=SP-96;bp::notify(c,bp::Seam::body_renderer);
 const unsigned s=SP-496,p=scratch?kScratchpadBase+0x800:0x500800,part=0x500700;
 st32(s+296,0x127ab0);st32(s+352,0x1db93c);st32(s+384,0x1d582c);
 st8(actor+28080+119,128);st32(part+20,0);st32(p+44,0);
 const int xy[4][2]={{300,120},{360,120},{300,200},{360,200}};
 at1_actor_projection::Part projection;
 for(int i=0;i<4;++i){
  projection.add({std::uint16_t((1728+xy[i][0]+offset)*16),std::uint16_t((1824+xy[i][1])*16),0,
                  i>=2 && !(triangles&(1u<<(i-2)))});
 }
 constexpr unsigned image=23,descriptor=0xadeae0+320*image;
 st16(descriptor+16,4);st16(descriptor+304,2);st16(descriptor+306,2);
 st64(descriptor+32,0x20157c85ddb09d00ull);
 c.r[29].w[0]=s;c.r[20].w[0]=actor+28080;c.r[19].w[0]=part;c.r[21].w[0]=image;
 c.r[30].w[0]=0xd01850;
 screen_source::submit.store(+[](Cpu&,const screen_source::Draw &){return true;});
 at1_actor_projection::start(c,{},true);
 auto *invocation=at1_actor_projection::active(c);
 invocation->component=part;invocation->part=projection;
 auto group=std::make_shared<at1_hse_timeline::Group>(1);
 group->front().offset=part;group->front().width=32;group->front().height=32;
 invocation->pose={group,0,0,0};
 at1_primitive_source::projected_hse(c,at1_primitive_source::HseShape::strip);
 at1_actor_projection::finish(c);
}
void draw_target(int offset=0,bool scratch=false,unsigned triangles=3,bool overlap=false){
 // Use the actual Screen publication. The retired packet address is irrelevant.
 Cpu c{};c.r[4].w[0]=B;bp::notify(c,bp::Seam::target_draw_begin);
 target_part(offset,scratch,triangles,ENEMY2);
 if(overlap)target_part(offset,scratch,3,ENEMY1);
 c.r[23].w[0]=B;bp::notify(c,bp::Seam::target_draw_end);
}
void target_present(int offset=0,bool scratch=false,bool viewport_matches=true,bool source_matches=true,bool success=true,
                    unsigned playout_ticks=0,unsigned triangles=3,bool overlap=false){
 draw_target(offset,scratch,triangles,overlap);submit(success,viewport_matches,source_matches,playout_ticks);
}
void target_accept(unsigned pad=0,unsigned fault=0){
 setup_cpu();st32(0xadea30,pad);g_cpu.budget=100000;g_cpu.r[4].w[0]=B;g_cpu.r[29].w[0]=SP;g_cpu.r[31].w[0]=0x1cf874;
 dispatch_mode=fault;st32(SP+40,0x1d12d8); // evaluator caller stack, distinct from setup-ready call
 target_accept_native(g_cpu,0,0);check(g_cpu.pc==0x1cf874&&ld32(0xadea30)==pad,"original target caller/pad continuation");
}
void target_kernel_fixture(int count=2,bool reverse=true){
 fixture();setup_cpu();st16(A+598,0);st16(A+606,0);
 target_list(count,reverse);
 g_cpu.r[4].sd[0]=TARGET;g_cpu.r[20].sd[0]=B;g_cpu.r[29].sd[0]=SP-48;g_cpu.r[31].sd[0]=0x1d14f8;
 g_cpu.pc=0x1d14bc;g_cpu.budget=0;
 kernel::current()->wait_id=47; // stale wait_id is legal, but must remain identical
 st32(SP-48+40,0x1cf874);st32(SP-48+88,0x1d12d8);
}
void target_kernel_proof(const std::vector<char>&elf){
 for(int count:{1,2,8})for(bool reverse:{false,true})for(int i=0;i<count;++i){
  target_kernel_fixture(count,reverse);st32(0xadea28,0xffff0000u);auto saved=g_cpu;auto before=dispatch_count;
  auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
  check(kernel::set_battle_target_pointer_focus(g_cpu,0x1e2704,TARGET,201+i),"production target focus refused");
  check(dispatch_count==before&&!std::memcmp(&saved,&g_cpu,sizeof saved),"target focus dispatched or changed CPU");
  check(target_plan().ordinal(tp::Order::ascending_x)==i&&
        target_plan().ordinal(tp::Order::descending_z)==(reverse?count-1-i:i),"both target ordinals");
  check(std::equal(bytes.begin(),bytes.end(),g_ram),"target focus wrote guest RAM");
 }
 for(int guard=0;guard<45;++guard){
  target_kernel_fixture();Cpu copy=g_cpu;Cpu*c=&g_cpu;unsigned pc=0x1e2704,target=TARGET;int id=202;
  switch(guard){
   case 0:tp::encounter.clear();break;case 1:c=&copy;break;case 2:kernel::g_ee_thread={};break;
   case 3:kernel::current()->status=kernel::kReady;break;case 4:kernel::current()->wait=kernel::kWaitSleep;break;
   case 5:kernel::g_guest_calls.push_back(0x1e268c);break;case 6:kernel::g_recipe_call=true;break;
   case 7:kernel::g_text_call=true;break;case 8:kernel::g_battle_call=true;break;case 9:kernel::g_in_handler=true;break;
   case 10:kernel::g_reschedule=true;break;case 11:kernel::g_pending_alarms.push_back(1);break;
   case 12:pending_hw=1;break;case 13:stopped=true;break;case 14:g_cpu.pc|=kUnwind;break;
   case 15:g_cpu.cop0[12]|=2;break;case 16:pc+=4;break;case 17:target+=16;break;
   case 18:g_cpu.r[4].w[0]+=16;break;case 19:g_cpu.r[20].w[0]+=16;break;
   case 20:g_cpu.r[31].w[0]+=4;break;case 21:g_cpu.r[28].w[0]=0;break;
   case 22:st32(SP-48+40,0);break;case 23:st32(SP-48+88,0);break;
   case 24:g_cpu.r[29].w[0]+=4;break;case 25:kernel::current()->stack_size=16;break;
   case 26:st32(0x863dd0,B+16);break;case 27:at1_battle_initiative::encounter.require(B+at1_battle_initiative::queue_offset).force(78);break;
   case 28:st16(A+598,3);break;case 29:st16(B+0x1a8000+6340,1);break;
   case 30:st16(B+0x1a8000+6342,1);break;case 31:target_plan().append(201);break;
   case 32:target_list(9,false);break;case 33:st8(ENEMY2+35817,0);break;
   case 34:st32(ENEMY2+36,207);break;case 35:st32(A+32,1);break;
   case 36:st8(ENEMY2+35815,1);break;case 37:st32(ENEMY2+32,0);break;case 38:id=999;break;
   case 39:st8(ENEMY2+35793,0);break;
   case 40:st8(A+35904*3+35817,1);st32(A+35904*3+36,202);break;
   case 41:st8(0x1e2704,ld8(0x1e2704)^1);break;
   case 42:st32(0xadea28,0x20);break;case 43:st32(0xadea30,0x2000);break;
   case 44:kernel::current()->id=2;break;
  }
  auto saved=*c;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto before=dispatch_count;
  if(kernel::set_battle_target_pointer_focus(*c,pc,target,id))throw std::runtime_error("target preflight admitted guard "+std::to_string(guard));
  check(before==dispatch_count&&!std::memcmp(&saved,c,sizeof saved)&&std::equal(bytes.begin(),bytes.end(),g_ram),"target preflight changed CPU/RAM");
  if(guard==41)std::memcpy(g_ram+0x1e2704,elf.data()+0x1e2704-0xff000,1);
 }
 std::cout<<"target focus kept CPU and RAM unchanged and rejected invalid battle bindings PASS\n";
}
unsigned post_fault=0;
void fault_after_observe(Cpu &,bp::Seam seam){
 if(seam!=bp::Seam::before_target_selector||!post_fault)return;
 const auto fault=post_fault;post_fault=0;
 switch(fault){
 case 1:transport.publish_environment({true,false,false,7});break;
 case 2:transport.publish_environment({true,true,false,8});break;
 case 3:tick+=3;break;
 case 4:at1_battle_initiative::encounter.require(B+at1_battle_initiative::queue_offset).force(78);break;
 case 5:target_plan().focus(202);break;
 case 6:target_list(2,false);break;
 case 7:st32(ENEMY1+36,999);break;
 case 8:target_plan().append(201);break;
 case 9:st8(ENEMY2+35817,0);break;
 case 10:st32(0xadea28,0x10);break;
 }
}
void target_cancel_case(){
 after_observe=fault_after_observe;
 bp::set_hooks({observe,pressed,count_target_focus,
   [](Cpu&c,unsigned p){return checked_guest_selector(c,p,true);},nullptr,nullptr,battle_body_drawn,primitive_drawn});
 // The host can see the new picture before the corresponding EE receipt.
 // Right-click must wait for that exact image just like targeting and wheel.
 target_birth();target_present();draw_target(150);const auto incoming=post_picture();
 transport.shown_scene(0,incoming);
 check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"queued cancel waiting for target ACK");
 target_accept();check(g_cpu.r[2].sw[0]==-1&&co.battle_binding().active,"cancel outran the displayed body image");
 check(present_result(incoming,true),"target ACK after cancel click");co.frame_boundary(ram());
 target_accept();check(g_cpu.r[2].sw[0]==1&&!co.battle_binding().active,"cancel lost its exact displayed target image");
 for(int selected:{0,1}){
  target_birth();target_plan().focus(201+selected);target_present();
  const auto setters=target_setters,dispatches=dispatch_count;
  const auto before=std::vector<unsigned char>(g_ram+B,g_ram+B+0x1b2ba0);
  check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"target right click not owned");
  target_accept();
  check(g_cpu.r[2].sw[0]==1,"original target cancel did not return1");
  check(target_setters==setters&&dispatch_count==dispatches,"cancel invoked focus setter");
  check(std::equal(before.begin(),before.end(),g_ram+B),"cancel committed target or changed target list");
  check(!co.battle_binding().active,"original return did not retire target owner");
  check(!transport.click(tick,320*65536/640,140*65536/448,true).owned,"same ACK replay after cancel");
  check(ld32(0xadea30)==0&&ld32(0xadea28)==0,"cancel wrote global pad");
 }

 for(unsigned fault=1;fault<=10;++fault){
  transport.publish_environment({true,true,false,7});target_birth();target_present();
  check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"queued negative cancel");
  post_fault=fault;target_accept();
  check(g_cpu.r[2].sw[0]==-1,"post-staging stale state emitted cancel");
 }
 transport.publish_environment({true,true,false,7});target_birth();target_present();
 check(transport.click(tick,320*65536/640,140*65536/448,true).owned,"queued arbitration cancel");
 setup_cpu();auto &c=g_cpu;c.r[4].w[0]=TARGET;c.r[29].w[0]=SP-48;c.r[31].w[0]=0x1d14f8;
 st32(SP-8,0x1cf874);st32(SP+40,0x1d12d8);bp::notify(c,bp::Seam::before_target_selector);
 c.r[29].w[0]-=16;
 check(co.selector_pressed(c,{g_ram,kRamSize},0x2000)==0x2000,"native confirm not preserved");
 check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"late native input revoked target keyboard");
 check(!click(320,140).generation,"late native input retained target pointer");
 check(co.selector_pressed(c,{g_ram,kRamSize},0,true)==0,"native confirm left queued cancel");
 target_accept();check(g_cpu.r[2].sw[0]==-1,"cancel replayed after native confirm");
 for(bool wide:{false,true}){
  transport.publish_environment({true,true,wide,7});target_birth();
  check(!transport.click(tick,100,100,true).owned,"target birth invented cancel surface");
  target_present(0,false,true,!wide);
  if(wide)check(!transport.click(tick,100,100,true).owned,"unproved wide target cancel enabled");
 }
 transport.publish_environment({true,true,false,7});birth();present();
 const auto blocked=transport.click(tick,100,100,true);desktop_input::PointerCommand command{};
 check(!transport.take(tick,blocked.generation,command),"command stage queued target cancel");
 Cpu inert{};inert.pc=123;inert.budget=42;const auto saved=inert;bp::set_hooks({});
 check(bp::scoped_cancel_read(inert,17)==17&&!std::memcmp(&inert,&saved,sizeof inert),"default cancel hook not inert");
}

void target_wheel_case(){
 after_observe=fault_after_observe;
 bp::set_hooks({observe,pressed,count_target_focus,
   [](Cpu&c,unsigned p){return co.selector_pressed(c,{g_ram,kRamSize},p,true);},
   [](Cpu&c,unsigned p,bool down){return co.battle_navigation_pressed(c,dp::Coordinator::SourceRam{g_ram,kRamSize,+[](std::uint32_t at,std::size_t count){
       check(at!=0 || count!=kRamSize,"battle navigation observed the entire guest RAM");
   }},p,down);},nullptr,battle_body_drawn,primitive_drawn});
 for(int n:{2,8})for(int initial=0;initial<n;++initial)for(int direction:{-1,1}){
  target_birth();
  target_list(n,true,initial);
  target_present();const auto before=dispatch_count;
  check(transport.wheel(tick,320*65536/640,140*65536/448,-direction).owned,"wheel surface");
  click(320,140); // queued confirm must be discarded after navigation
  target_accept();const int h=(n-1-initial+direction+n)%n;
  check(target_plan().ordinal(tp::Order::descending_z)==h&&target_plan().ordinal(tp::Order::ascending_x)==n-1-h,"original directional wrap/focus mismatch");
  check(g_cpu.r[2].sw[0]==-1&&co.battle_binding().active,"wheel changed native battle stage");
  check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"wheel revoked authenticated keyboard lease");
  check(dispatch_count==before&&target_plan().committed().size()==0,"wheel used host dispatch/target commit");
  check(ld32(0xadea30)==0&&ld32(0xadea28)==0,"wheel changed pad");
  target_accept();check(g_cpu.r[2].sw[0]==-1&&target_plan().ordinal(tp::Order::ascending_x)==n-1-h,"queued click or wheel replay");
  target_present();check(transport.wheel(tick,320*65536/640,140*65536/448,direction).owned,"new ACK did not rearm wheel");
  target_accept();check(target_plan().ordinal(tp::Order::ascending_x)==initial,"reverse wheel did not restore original selected target");
 }

 for(unsigned fault=1;fault<=10;++fault){
  transport.publish_environment({true,true,false,7});target_birth();target_present();
  check(transport.wheel(tick,320*65536/640,140*65536/448,1).owned,"negative wheel queue");
  post_fault=fault;target_accept();
  check(g_cpu.r[2].sw[0]==-1,"stale wheel changed stage");
  if(fault!=5&&fault!=10)check(target_plan().ordinal(tp::Order::ascending_x)==0,"stale wheel changed target");
 }
 transport.publish_environment({true,true,false,7});target_birth();
 st8(ENEMY1+35793,0);tp::build(TARGET,0,A);
 target_present();transport.wheel(tick,320*65536/640,140*65536/448,1);target_accept();
 check(target_plan().ordinal(tp::Order::ascending_x)==0&&g_cpu.r[2].sw[0]==-1,"single target wheel changed state");
 target_birth();target_present();transport.wheel(tick,-1,100,1);target_accept();
 check(target_plan().ordinal(tp::Order::ascending_x)==0&&g_cpu.r[2].sw[0]==-1,"outside wheel accepted");
 target_birth();target_present(0,false,true,true,false);
 check(!transport.wheel(tick,100,100,1).owned,"failed ACK wheel enabled");
 target_birth();target_present();transport.wheel(tick,320*65536/640,140*65536/448,1);
 setup_cpu();auto &c=g_cpu;c.r[4].w[0]=TARGET;c.r[29].w[0]=SP-48;c.r[31].w[0]=0x1d14f8;
 st32(SP-8,0x1cf874);st32(SP+40,0x1d12d8);bp::notify(c,bp::Seam::before_target_selector);c.r[29].w[0]-=16;
 check(co.selector_pressed(c,{g_ram,kRamSize},0x2000)==0x2000,"native confirmation changed");
 check(co.battle_navigation_pressed(c,{g_ram,kRamSize},0,false)==0&&co.battle_navigation_pressed(c,{g_ram,kRamSize},0,true)==0,"native confirmation left pending wheel");
 target_accept();check(target_plan().ordinal(tp::Order::ascending_x)==0&&g_cpu.r[2].sw[0]==-1,"wheel replay after native confirmation");
 transport.publish_environment({true,true,true,7});target_birth();target_present(0,false,true,false);
 check(!transport.wheel(tick,100,100,1).owned,"wide wheel enabled without geometry");
 transport.publish_environment({true,true,false,7});birth();present();
 check(transport.wheel(tick,100,100,1).owned,"command wheel surface missing");accept();check(ld16(W+1068)==1,"outside proven ring geometry moved command");
 bp::set_hooks({});Cpu inert{};const auto saved=inert;
 check(bp::scoped_navigation_read(inert,17,false)==17&&bp::scoped_navigation_read(inert,19,true)==19&&!std::memcmp(&inert,&saved,sizeof inert),"default navigation hook not inert");
}

unsigned ring_fault=0;
void ring_after_observe(Cpu &c,bp::Seam seam){
 if(seam!=bp::Seam::before_ring_navigation||!ring_fault)return;
 switch(ring_fault){
 case 1:transport.publish_environment({true,false,false,7});break;
 case 2:transport.publish_environment({true,true,false,8});break;
 case 3:tick+=3;break;
 case 4:st16(W+1068,1);break;
 case 5:st32(A+36,999);break;
 case 6:st8(W+40,1);st8(W+1144,1);st8(A+578,0);break;
 case 7:st32(W+1480,0);break;
 case 8:st32(0xadea28,1);break;
 case 9:{auto saved=ld32(c.r[29].w[0]+16);st32(c.r[29].w[0]+16,0);check(co.battle_ring_read(c,{g_ram,kRamSize},0,0x2b9dc0)==0,"bad ring stack operand");st32(c.r[29].w[0]+16,saved);break;}
 case 10:st32(W+1464,0x3f800000);break;
 case 11:st32(W+1136,0);break;
 case 12:st8(W+1076,1);break;
 case 13:st32(0xadea30,0x2000);break;
 case 14:st32(W+1480,0x3f800000);st32(0xa79390,0x3f800000);break;
 }ring_fault=0;}

void prepare_ring(unsigned initial) {
 birth();
 Cpu init{};
 init.r[4].w[0]=W;
 init.r[29].w[0]=SP;
 init.r[31].w[0]=0x77777770;
 init.budget=100000;
 ring_ctor_native(init,0,0);
 const auto flags=ld64(W+1072),extra=ld64(W+1080);
 const auto speed=ld32(W+1480);
 birth();
 st64(W+1072,flags);
 st64(W+1080,extra);
 st32(W+1480,speed);
 st32(W+1472,speed);
 st16(W+1068,initial);
 Cpu phase{};
 phase.r[4].w[0]=W;
 phase.r[31].w[0]=0x77777770;
 phase.budget=10000;
 phase_native(phase,0,0);
 st32(W+1464,ld32(W+1468));
}

void ring_case(bool wheel) {
 if(wheel){
   after_observe=ring_after_observe;
   bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus,
 [](Cpu&c,unsigned p){return co.selector_pressed(c,{g_ram,kRamSize},p,true);},
 [](Cpu&c,unsigned p,bool d){return co.battle_navigation_pressed(c,{g_ram,kRamSize},p,d);},
 [](Cpu&c,unsigned p,unsigned pc){return co.battle_ring_read(c,dp::Coordinator::SourceRam{g_ram,kRamSize,+[](std::uint32_t at,std::size_t count){
       check(at!=0 || count!=kRamSize,"battle navigation observed the entire guest RAM");
   }},p,pc);},nullptr,primitive_drawn});
 } else {
   bp::set_hooks({observe,pressed,kernel::set_battle_target_pointer_focus});
 }
 for(bool pressed_edge:{false,true})for(unsigned pad:{0x20u,0x80u})for(int initial=0;initial<3;++initial){
  if(wheel && !pressed_edge)continue;
  prepare_ring(initial);
  if(wheel)present();
  const auto before=dispatch_count;
  st32(0xadea28,wheel ? 0xffff0000u : pad);
  const int direction=pad==0x80 ? 1 : -1;
  if(wheel)check(transport.wheel(tick,300*65536/640,190*65536/448,direction).owned,"wheel queue");
  accept(!wheel && pressed_edge ? pad : 0);
  const unsigned expected=pressed_edge ? (initial+(pad==0x20?1:2))%3 : initial;
  check(ld16(W+1068)==expected,"original ring selector edge/repeat mismatch");
  check(dispatch_count==before,"ring dispatched checked setter");
  check(g_cpu.r[2].sw[0]==-1,"ring navigation exited command stage");
  check((ld32(W+1472)>>31)==unsigned(pad==0x80),"native animation sign mismatch");
  if(wheel){
   check(ld32(0xadea28)==0xffff0000u&&ld32(0xadea30)==0,"wheel mutated global pad");
   check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"wheel lost keyboard lease");
  }
  st32(0xadea28,0);
  st32(0xadea30,0);
  accept();
  check(ld16(W+1068)==expected,"neutral ring input replay");
  if(!wheel)continue;
  for(int i=0;i<64;++i)accept();
  check(ld32(W+1464)==ld32(W+1468),"original ring animation did not settle");
  present();
  check(transport.wheel(tick,300*65536/640,190*65536/448,-direction).owned,"reverse wheel queue");
  accept();
  check(ld16(W+1068)==unsigned(initial),"reverse native wheel");
 }
 if(!wheel)return;

 for(unsigned fault=1;fault<=14;++fault){
  if(fault==13)continue;transport.publish_environment({true,true,false,7});unsigned initial=0;
  prepare_ring(initial);
  present();transport.wheel(tick,300*65536/640,190*65536/448,1);ring_fault=fault;const auto before=dispatch_count;accept();
  check(ld16(W+1068)==(fault==4?1:0),"stale ring wheel moved selector");check(dispatch_count==before,"stale wheel invoked setter");st32(0xa79390,0x3dfa35d9);
 }
 transport.publish_environment({true,true,false,7});

 {unsigned initial=1;prepare_ring(initial);
  st8(W+41,1);st8(W+1176,1);st8(A+581,0);present();
  transport.wheel(tick,300*65536/640,190*65536/448,1);ring_fault=13;
  setup_cpu();g_cpu.budget=1000000;g_cpu.r[4].w[0]=B;g_cpu.r[29].w[0]=SP+48;g_cpu.r[31].w[0]=0x1cf874;
  accepted_native(g_cpu,0,0);check(g_cpu.pc==0x1cf874&&g_cpu.r[2].sw[0]==-1&&ld16(W+1068)==1,"native disabled confirm arbitration");
  st32(0xadea30,0);accept();check(ld16(W+1068)==1,"native confirm left pending wheel");
 }
 for(unsigned mode=0;mode<2;++mode){unsigned initial=0;prepare_ring(initial);
  transport.publish_environment({true,true,false,7});
  if(mode==1){render_sword();submit(false);}else present();
  auto result=transport.wheel(tick,mode==0?1:300*65536/640,mode==0?1:190*65536/448,1);
  if(mode)check(!result.owned,"failed ACK admitted ring wheel");accept();check(ld16(W+1068)==0,"unproven ring wheel moved");
 }
 transport.publish_environment({true,true,true,7});
 {unsigned initial=0;prepare_ring(initial);
  // Source x=[410,470] appears at [387.5,432.5] on the wide display.
  present(130);const auto before=dispatch_count;
  const auto wheel_wide=[](int x){return transport.wheel_window(tick,2*x,305,{0,0,1280,720},7,-1);};
  wheel_wide(455);accept();check(ld16(W+1068)==0,"wide wheel navigated at untransformed icon coordinates");
  check(wheel_wide(400).generation!=0,"wide wheel did not acquire the shown ring");
  accept();check(ld16(W+1068)==1&&dispatch_count==before&&g_cpu.r[2].sw[0]==-1,
                 "wide wheel did not select the next command in the original ring");
 }
 transport.publish_environment({true,true,false,7});
}

void hover_case(){
 birth();
 constexpr unsigned icon=SP-640;
 for(unsigned offset : {64,68,72,76}) st32(icon+offset,128);
 present();
 const auto color=source_draws[0].vertices[0].rgba;
 const auto before=dispatch_count;
 for(int x:{316,317,318}){
  transport.hover_window(tick,x,190,{0,0,640,448},7);
  accept();
  check(dispatch_count==before && ld16(W+1068)==1 && ld16(A+598)==8,"motion rotated the command ring");
  present();
  const auto tint=source_draws[0].vertices[0].rgba;
  check(color!=tint && (color>>24)==(tint>>24),"hover missed icon or changed alpha");
 }
 transport.cancel_hover();
 present();
 check(source_draws[0].vertices[0].rgba==color,"hover survived pointer exit");
 click(320,190);
 accept();
 check(dispatch_count==before+1 && ld16(A+598)==0,"click after hover did not confirm the icon");
 target_birth();
 target_present();
 transport.hover_window(tick,320,140,{0,0,640,448},7);
 target_accept();
 check(target_plan().ordinal(tp::Order::ascending_x)==1 && target_plan().committed().empty(),
       "target hover must move only the target cursor");
}

/* SDL BATTLE HOST */
int main(int argc,char **argv){try{
 check(argc==2||argc==3,"ELF and optional source fault");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 bp::set_hooks({observe,pressed,count_target_focus,
     [](Cpu &c,unsigned original){return checked_guest_selector(c,original,true);},
     nullptr,nullptr,battle_body_drawn,primitive_drawn,
     [](unsigned stack,unsigned primitive){return co.battle_icon_hovered(stack,primitive,draw_ram(stack));}});
 check(co.bind_cold_boot(bp::retail_sha256),"actual SHA binding");
#ifdef AT1_BATTLE_SDL_HOST
 if(argc==3 && std::string_view(argv[2])=="sdl"){sdl_battle_host();co.cancel();return 0;}
#endif
 transport.publish_environment({true,true,false,7});
 if(argc==3) {
  const std::string_view scenario=argv[2];
  target_wheel=scenario=="target-wheel";
  ring_navigation=scenario=="ring" || scenario=="ring-wheel";
  forbid_target_commit=target_wheel || scenario=="target-cancel";
  if(ring_navigation || forbid_target_commit || scenario=="hover"){
   if(scenario=="hover")hover_case();
   else if(ring_navigation)ring_case(scenario=="ring-wheel");
   else if(target_wheel)target_wheel_case();
   else target_cancel_case();
   co.cancel();
   std::cout<<scenario<<" PASS\n";
   return 0;
  }
  struct SourceCase {bp::Seam seam;unsigned pc;};
  const SourceCase cases[]{
   {bp::Seam::command_enter,0x1d04c8},{bp::Seam::command_ready,0x1d0698},
   {bp::Seam::command_return,0x1d07f0},{bp::Seam::draw_begin,0x2ba528},
   {bp::Seam::draw_end,0x2ba8b8},{bp::Seam::icon_enter,0x2ba288},
   {bp::Seam::label_drawn,0x2ba510},
   {bp::Seam::before_selector,0x2b9df4},{bp::Seam::target_enter,0x1d12e4},
   {bp::Seam::target_return,0x1d15c8},{bp::Seam::target_ready,0x1d149c},
   {bp::Seam::target_draw_begin,0x1ced54},{bp::Seam::target_draw_end,0x1cf648},
   {bp::Seam::body_enter,0x1d573c},{bp::Seam::body_renderer,0x1db800},
   {bp::Seam::before_target_selector,0x1e2704},
   {bp::Seam::actor_reset,0x1d5104},{bp::Seam::before_ring_navigation,0x2b9da8},
  };
  const auto index=std::stoul(argv[2]);check(index<std::size(cases),"source case");
  birth();present();click();
  const auto site=cases[index];const auto instruction=ld32(site.pc);
  st32(site.pc,instruction^1u);g_cpu.r[10].w[0]=3;
  const auto cpu=g_cpu;const auto memory=std::vector<unsigned char>(g_ram,g_ram+kRamSize);
  const auto dispatches=dispatch_count;
  co.battle_observe(g_cpu,site.seam,ram());
  check(!std::memcmp(&g_cpu,&cpu,sizeof cpu)&&std::equal(memory.begin(),memory.end(),g_ram),"invalid source notification mutated game state");
  check(dispatch_count==dispatches&&!co.battle_binding().active,"invalid source notification dispatched or retained battle");
  check(!click().owned,"invalid source notification retained clickable pixels");
  st32(site.pc,instruction);birth(false);
  check(!co.battle_binding().active,"repair silently restored cancelled source identity");
  return 0;
 }
 target_kernel_proof(elf);
 // Full original setter closure, including the 1024-byte clear and real VU
 // identity/sincos/rotation. Full Cpu (including upper lanes/PC/RA/FCR/VU) restored.
 for(int count:{1,3,10}){
  fixture();st32(W+1440,count);st16(W+1066,count);st16(W+1068,0);
  for(int i=0;i<count;++i)st8(W+1144+32*i,3);
  setup_cpu();auto saved=g_cpu;auto before=dispatch_count;
  check(kernel::set_battle_pointer_focus(g_cpu,0x2b9df4,W,0),"checked original setter refused");
  check(dispatch_count==before+1&&g_cpu.budget>0&&saved.budget-g_cpu.budget<=8922,"source-derived budget bound");
  saved.budget=g_cpu.budget;check(!std::memcmp(&saved,&g_cpu,sizeof saved),"battle setter changed caller ABI");
 }
 // Preflight is mutation-free, including insufficient budget, foreign CPU,
 // code drift, pending native input and native continuation/stack mismatch.
 for(int guard=0;guard<7;++guard){
  fixture();setup_cpu();Cpu copy=g_cpu;Cpu *c=&g_cpu;
  if(guard==0)g_cpu.budget=kernel::battle_pointer_setter_budget-1;
  if(guard==1)c=&copy;
  if(guard==2)st32(SP-16,0x1d0708);
  if(guard==3)st32(0xadea28,0x20);
  if(guard==4)pending_hw=1;
  if(guard==5)st32(0x341ff8,0);
  if(guard==6)g_cpu.r[18].w[0]+=16;
  auto saved=*c;auto bytes=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto before=dispatch_count;
  check(!kernel::set_battle_pointer_focus(*c,0x2b9df4,W,0),"unsafe setter preflight admitted");
  check(before==dispatch_count&&!std::memcmp(&saved,c,sizeof saved)&&std::equal(bytes.begin(),bytes.end(),g_ram),"refused setter mutated state");
  if(guard==5)std::memcpy(g_ram+0x341ff8,elf.data()+0x341ff8-0xff000,4);
 }
 // A partial/yielded/wrong-thread/budget-violating call cannot fabricate return.
 for(unsigned mode=1;mode<=4;++mode){fixture();setup_cpu();dispatch_mode=mode;bool fatal=false;
  try{kernel::set_battle_pointer_focus(g_cpu,0x2b9df4,W,0);}catch(...){fatal=true;}
  check(fatal&&stopped&&kernel::g_battle_call,"partial original setter did not fail fatal");
 }
 // Click image T, THEN ACK T+1 with a disjoint pulsing quad. Transport retains
 // BOTH clocks; coordinator must select T from ACK history, not latest geometry.
 birth();st32(0xadea28,0xffff0000u);present();ps2::at1_input_prompts::accepted_input(ps2::at1_input_prompts::Device::xbox);
 const auto image=tick;auto result=click();check(result.owned&&!result.buttons,"battle typed click");
 check(ps2::at1_input_prompts::snapshot().device==ps2::at1_input_prompts::Device::xbox,"queue insertion stole input mode");
 present(100);check(tick==image+1,"consecutive immutable image witness");auto before=dispatch_count;accept();
 check(dispatch_count==before+1&&ld16(A+598)==0&&ld16(A+606)==0,"click T replaced by newer ACK quad");
 check(ld32(0xadea28)==0xffff0000u,"mouse click changed native neutral encoding");
 check(ps2::at1_input_prompts::snapshot().device==ps2::at1_input_prompts::Device::keyboard_mouse,"accepted battle click did not select keyboard/mouse prompts");
 check(!co.battle_binding().active,"original accepted command did not retire stage4");
 check(!transport.click(tick,100,100,false).owned,"consumed command still published");
 // Original Attack switch reaches the original target6 request; target click is
 // unsupported and cannot reach any lower owner. No attack execution is claimed.
 Cpu c{};c.budget=100000;c.r[4].w[0]=A;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;attack_native(c,0,0);
 check(native_stage==6,"original Attack -> native target6 transition");
 bp::notify(c,bp::Seam::target_enter);check(co.owner()==dp::Owner::none&&!co.battle_binding().active,"target stage clicked through");
 bp::notify(c,bp::Seam::target_return);check(!co.battle_binding().active,"target return resurrected old command");
 // Latest-only fallback would confirm each of these refused unknown/stale IDs.
 birth();present();const auto generation=click(20,20).generation;
 transport.publish({desktop_input::SurfaceKind::menu,generation,tick-1,false,false});click();before=dispatch_count;accept();
 check(dispatch_count==before&&ld16(A+598)==8&&ld16(W+1068)==1,"unknown clicked image fell back to latest ACK");
 birth();present();click();tick+=3;before=dispatch_count;accept();
 check(dispatch_count==before&&ld16(A+598)==8,"age3 image accepted");
 birth();present();++tick;click();present(100);++tick;before=dispatch_count;accept();
 check(dispatch_count==before&&ld16(A+598)==8,"age3 clicked image accepted behind fresh event/latest ACK");
 birth();present();click();tick+=2;before=dispatch_count;accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"age2 exact image refused");
 // Original command_return -1 leaves the lifetime generation, cancels pending
 // intent, and ordinary keyboard/gamepad confirms its own selected ID3.
 birth();present();auto native_generation=co.battle_binding().generation;accept();
 check(co.battle_binding().generation==native_generation&&co.battle_binding().active,"-1 evaluation invented new generation");
 click();before=dispatch_count;accept(0x2000);
 check(dispatch_count==before&&ld16(A+598)==3,"native controller did not retain selected command3");
 birth();present();click();setup_cpu();st32(0xadea28,0xffff0020u);before=dispatch_count;bp::notify(g_cpu,bp::Seam::before_selector);
 check(dispatch_count==before&&ld16(W+1068)==1,"held native navigation lost before setter");
 st32(0xadea28,0);bp::notify(g_cpu,bp::Seam::command_return);
 birth();present();click();setup_cpu();before=dispatch_count;bp::notify(g_cpu,bp::Seam::before_selector);
 check(dispatch_count==before+1&&ld16(W+1068)==0,"pending evaluation did not run original setter");
 native_generation=co.battle_binding().generation;g_cpu.r[18].w[0]=B;g_cpu.r[19].sd[0]=-1;g_cpu.r[29].w[0]=SP;
 bp::notify(g_cpu,bp::Seam::command_return);
 g_cpu.r[4].w[0]=W+40;g_cpu.r[29].w[0]=SP-48;g_cpu.r[31].w[0]=0x2b9dfc;
 check(co.battle_binding().active&&co.battle_binding().generation==native_generation&&pressed(g_cpu,0)==0,"-1 return retained pending selector pulse");
 // No original label seam means no sealed sword fallback. A failed Present
 // leaves the previous visible sword usable, while focus loss retires input.
 birth();render_sword(0,false);submit();check(!click().owned,"draw_end sealed before label");
 birth();present();click();render_sword(130);submit(false);before=dispatch_count;accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"failed Present discarded the visible sword's action");
 battle_picture_retirement_proof();
 // A held image remains actionable. This does not extend an old event.
 birth();present();tick+=12;co.frame_boundary(ram());before=dispatch_count;
 check(click().generation!=0,"held displayed sword unavailable");accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"held image lost fresh action");
 // A delayed pre-navigation image cannot steal control back after key-up.
 birth();present();render_sword();const auto older=post_picture();
 setup_cpu();st32(0xadea28,0xffff0020u);bp::notify(g_cpu,bp::Seam::before_selector);st32(0xadea28,0);
 check(present_result(older,true),"in-flight pre-navigation ACK missing");co.frame_boundary(ram());
 check(!click().generation,"late pre-navigation ACK rearmed stale sword");
 present();render_sword();
 setup_cpu();st32(0xadea28,0xffff0020u);bp::notify(g_cpu,bp::Seam::before_selector);st32(0xadea28,0);
 submit();check(!click().generation,"pre-navigation draw submitted after key-up rearmed stale sword");
 check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"held input dropped the keyboard lease");
 present();before=dispatch_count;check(click().generation!=0,"post-navigation image refused");accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"fresh post-navigation sword missed");
 birth();present();render_sword(130);
 const auto next=post_picture();
 transport.shown_scene(0,next,{},{});
 click(440);before=dispatch_count;accept();
 check(dispatch_count==before,"click outran collection's matching ACK");
 check(present_result(next,true),"matching ACK after click");
 co.frame_boundary(ram());accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"click lost its exact shown source before EE drained the ACK");
 birth();present();
 transport.shown_scene(0,tick,{},{},tick+1);
 click();before=dispatch_count;accept();
 check(dispatch_count==before+1,"a repeated visual output lost its source-owned icon hit map");
 birth();present();click();transport.publish_environment({true,false,false,7});before=dispatch_count;accept();check(dispatch_count==before,"focus loss retained click");
 transport.publish_environment({true,true,false,7});birth();const auto old=co.battle_binding().generation;
 c={};c.r[19].w[0]=B;c.r[18].w[0]=A;c.r[29].w[0]=SP-48;bp::notify(c,bp::Seam::command_ready);
 check(!co.battle_binding().active&&co.owner()==dp::Owner::none&&old>0,"ready without entry invented birth");
 // Target uses the SAME immutable ACK history/current EE clock. Click T,
 // then ACK T+1 with another body position; original setter/target consumer
 // must commit enemy202 from T, never re-hit-test the latest draw.
 target_birth();st32(0xadea28,0xffff0000u);target_present();check(click(320,140).owned,"acknowledged target surface");target_present(100);
 auto target_before=target_setters;target_accept();
 check(target_setters==target_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1&&!co.battle_binding().active,"coordinator target -> original commit");
 check(ld32(0xadea28)==0xffff0000u,"target commit changed native neutral encoding");
 // The acknowledged target can arrive after newer disjoint bodies fill
 // the mailbox, then remain visible while a new event crosses two EE ticks.
 target_birth();
 for(int i=0;i<8;++i){draw_target(150);post_picture();}
 draw_target();const auto shown_target=post_picture();
 for(int i=0;i<25;++i){draw_target(150);post_picture();}
 check(present_result(shown_target,true),"late exact target ACK missing");co.frame_boundary(ram());
 check(click(320,140).generation!=0,"displayed enemy unavailable");target_before=target_setters;
 tick+=2;target_accept();
 check(target_setters==target_before+1&&target_plan().committed_at(0)==202,"late body did not commit the displayed enemy");
 sealed.clear();
 // Same production coordinator -> transport -> original setter/commit with
 // projected seam bytes in SPR. Empty scratch forwarding would lose this hit.
 target_birth();target_present(0,true);check(click(320,140).owned,"target published after ACK with invalid SPR packet");
 target_before=target_setters;target_accept();
 check(target_setters==target_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1,"SPR coordinator target -> original commit");
 target_birth();target_present();click(320,140);target_before=target_setters;target_accept(0x2000);
 check(target_setters==target_before&&target_plan().committed_at(0)==201,"native target keyboard/controller priority");
 target_birth();target_present();click(320,140);target_before=target_setters;
 c={};c.r[4].w[0]=ENEMY2;bp::notify(c,bp::Seam::actor_reset); // same address/ID reused after native reset
 target_accept();check(target_setters==target_before&&!co.battle_binding().active&&target_plan().committed().size()==0,"slot reuse resurrected ACK target");
 target_birth();target_present();click(320,140);tick+=3;target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0,"stale target ACK accepted");
 target_birth();target_present(-380);click(43,140);target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0,"4:3 accepted an enemy outside its aperture");
 // In widescreen, source x=[460,520] appears at display x=[425,470].
 // Click display x=430 (source x=466.67), outside the untransformed quad.
 transport.publish_environment({true,true,true,7});
 const auto click_wide=[&](int display_x) {
   return transport.click_window(tick,2*display_x,225,{0,0,1280,720},7,false);
 };
 // Fully in the widened bands, spanning the old 4:3 limit and partly
 // clipped at the fitted window edge. Coordinates below are display units.
 for(const auto &[offset,x]:{std::pair{-380,43},std::pair{360,600},std::pair{-330,65},std::pair{-430,10}}){
  target_birth();target_present(offset);
  check(click_wide(x).generation!=0,"visible widened body did not publish");
  target_before=target_setters;target_accept();
  check(target_setters==target_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1,
        "visible wide fringe or partial body did not commit enemy 202");
 }
 target_birth();target_present(-380,false,true,true,true,0,1);
 click_wide(61);target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0,"culled strip triangle produced a hit");
 click_wide(40);target_accept();
 check(target_setters==target_before+1&&target_plan().committed_at(0)==202,"emitted half-strip did not commit its enemy");
 target_birth();target_present(-380,false,true,true,true,0,3,true);
 click_wide(43);target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0,"overlap guessed an enemy from draw order");
 target_birth();target_present(160,true);
 check(click_wide(430).owned,"native wide ACK did not publish target");
 target_present(160,true,true,false);target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0&&click_wide(430).generation==0,
       "unproved source admitted a target despite successful render ACK");
 target_birth();target_present(160,true);
 click_wide(495);target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0,"raw unprojected coordinate selected a wide target");
 check(click_wide(430).owned,"native wide ACK did not publish target");
 target_present(70,true);target_accept();
 check(target_setters==target_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1,
       "wide exact historical image did not commit the clicked original target");
 transport.publish_environment({true,true,true,7,1280,720,2560,1440});
 target_birth();target_present(160,true);check(click_wide(430).generation!=0,"wide target before viewport mismatch");
 target_present(160,true,false);target_before=target_setters;target_accept();
 check(target_setters==target_before&&target_plan().committed().size()==0,"viewport mismatch retained a queued wide target");
 check(click_wide(430).generation==0,"viewport mismatch admitted target coordinates");
 check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"viewport mismatch revoked source keyboard");
 target_present(160,true);check(click_wide(430).generation!=0,"fresh native target was not published");
 target_accept();check(target_setters==target_before+1&&target_plan().committed_at(0)==202,"fresh native ACK missed live target");
 transport.publish_environment({true,true,false,7});
 // Wide sword: current label is not Attack (ID3 selected). Exact original
 // uncolored strip at source x=[410,470] becomes display x=[387.5,432.5].
 transport.publish_environment({true,true,true,7});
 const auto sword_wide=[&](int display_x){
   return transport.click_window(tick,2*display_x,305,{0,0,1280,720},7,false);
 };
 birth();present(-360);sword_wide(40);before=dispatch_count;accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"visible command in the wide band missed the original selector");
 birth();st16(W+1068,0);refuse_sword_producer=true;present(130);refuse_sword_producer=false;
 sword_wide(400);before=dispatch_count;accept();
 check(dispatch_count==before,"wide sword admitted counter without original draw return");
 birth();present(130);
 sword_wide(455);before=dispatch_count;accept();
 check(dispatch_count==before&&ld16(A+598)!=0,"untransformed sword hit selected Attack");
 check(sword_wide(400).owned,"wide sword not published after original draw and native scene ACK");
 present(230);accept();
 check(dispatch_count==before+1&&ld16(A+598)==0,"wide presented sword did not select Attack through original command");
 std::cout<<"wide emitted Attack sword -> exact ACK -> original command ID0 PASS\n";
 birth();st16(W+1068,0);render_sword(130,true,1,11);submit();
 check(sword_wide(400).generation!=0,"moving ring with a non-Attack icon must publish");
 render_sword(230,true,1,12);submit();before=dispatch_count;accept();
 check(dispatch_count==before+1&&ld16(A+598)==3&&ld16(A+606)==3,
       "wide historical non-Attack icon must invoke original setter and map to ID3");
 birth();render_sword(130,true,1,0,true);submit();
 check(sword_wide(400).generation!=0,"wide selected colored icon not published");
 before=dispatch_count;accept();check(dispatch_count==before+1&&ld16(A+598)==3,"selected colored icon missed original selector");
 birth();render_sword(130,true,0,11);submit();
 // Original selected ID3 frame [175,310) appears at [211.25,312.5).
 check(transport.click_window(tick,454,335,{0,0,1280,720},7,false).generation!=0,"wide native command label not published");
 before=dispatch_count;accept();check(dispatch_count==before+1&&ld16(A+598)==3,"wide label missed original selector");
 birth();st16(W+1068,0);st8(A+581,0);st8(W+41,1);st8(W+1176,1);
 render_sword(130,true,1);submit();sword_wide(400);
 before=dispatch_count;accept();check(dispatch_count==before&&ld16(A+598)==8,"drawn disabled command received confirm");
 birth();st16(W+1068,0);st32(W+1440,1);st16(W+1066,1);st16(W+1444,3);st32(W+1136,0x4a3468+96*3);
 st8(A+588,0);st8(A+596,0); // an actual source list need not contain Attack0
 render_sword(130,true,0);submit();sword_wide(400);
 before=dispatch_count;accept();check(dispatch_count==before+1&&ld16(A+598)==3,"command-only list required an Attack entry");
 transport.publish_environment({true,true,true,7,1280,720,2560,1440});
 birth();render_sword(130);submit();
 check(sword_wide(400).generation!=0,"wide command before viewport mismatch");
 render_sword(130);submit(true,false);before=dispatch_count;accept();
 check(dispatch_count==before,"viewport mismatch retained a queued wide command");
 check(sword_wide(400).generation==0,"viewport mismatch admitted command coordinates");
 check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"viewport mismatch revoked command keyboard");
 render_sword(130);submit();
 check(sword_wide(400).generation!=0,"fresh native command was not published");
 accept();check(dispatch_count==before+1&&ld16(A+598)==0,"fresh native ACK missed original command");
 transport.publish_environment({true,true,false,7});
 // Transport's legacy event freshness stays separate from clicked image token.
 transport.publish({desktop_input::SurfaceKind::menu,999,tick-1,false,false});transport.click(tick,1,2,false);
 desktop_input::PointerCommand command{};check(transport.take(tick,999,command)&&command.frame==tick&&command.presented_frame==tick-1,"transport clocks conflated");
 // Playout can separate the presented picture from the input clock.
 // The event still has only two ticks, independent of the displayed source.
 constexpr unsigned delay=1u;
 for(unsigned event_age:{0u,2u,3u}){
  birth();render_sword();submit(true,true,true,delay);
  check(click().generation!=0,"shown delayed original did not publish sword hit");
  tick+=event_age;before=dispatch_count;accept();
  check(dispatch_count==before+(event_age<=2)&&ld16(A+598)==(event_age<=2?0:8),
        "delayed sword action used incorrect source or event expiry");
 }
 target_birth();target_present(0,false,true,true,true,delay);
 check(click(320,140).generation!=0,"shown delayed original did not publish enemy hit");
 // A subsequent original moves the enemy; the queued click still belongs
 // to the older displayed geometry, not the latest draw.
 target_present(150);
 target_before=target_setters;target_accept();
 check(target_setters==target_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1,
       "new picture removed the older admitted enemy hit");
 transport.reset_scene_timeline(0);
 // Keyboard lease follows authenticated stage/actor/turn, not click age.
 for(bool wide:{false,true})for(bool target:{false,true}){
  transport.publish_environment({true,true,wide,7});
  if(target)target_birth();else birth();
  check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle birth inherited lease");
  if(target)target_present();else present();
  check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle ACK lacks lease");
  for(unsigned f=0;f<120;++f){++tick;co.frame_boundary(ram());
   check(pressed(g_cpu,0x1000)==0x1000,"battle changed native keyboard operand");
   check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle keyboard lifetime oscillated");}
  transport.publish_environment({true,false,wide,7});co.frame_boundary(ram());
  check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle focus retained lease");
  transport.publish_environment({true,true,wide,7});co.frame_boundary(ram());
  check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle regain invented ACK");
  if(target)target_present();else present();
  check(desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle fresh ACK missing");
  c={};c.r[4].w[0]=A;bp::notify(c,bp::Seam::actor_reset);co.frame_boundary(ram());
  check(!desktop_input::keyboard_navigation().active(tick,transport.environment()),"battle actor reset retained lease");
 }
 transport.publish_environment({true,true,false,7});
 target_birth();target_present();click(320,140);
 const auto dispatches=dispatch_count;
 target_accept(0,4);
 check(dispatch_count==dispatches&&!stopped&&!kernel::g_battle_call&&target_plan().committed_at(0)==202,
       "target focus entered the retired guest setter");
 // revoke() retires the publisher/ACK history/pending operand, not the native
 // stage identity. A fatal kernel call must not emit the next mouse pulse.
 check(pressed(g_cpu,0)==0&&!click(320,140).owned,"fatal target call left pending mouse pulse/surface");
 check(draw_reads>0,"battle draw source was never observed");
 co.cancel();std::cout<<"battle desktop kernel/coordinator immutable ACK + original setter/command/target PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''


@pytest.fixture(scope='module')
def battle_desktop(tmp_path_factory):
    # All scenarios start a fresh process. Compile the AOT and coordinator
    # once even when the SDL queue is available alongside the bare transport.
    try:
        sdl = sdl_flags()
    except SkipTest:
        sdl = None
    return build_battle_desktop(tmp_path_factory.mktemp('battle-desktop'), sdl)


def test_battle_desktop_kernel_coordinator(battle_desktop):
    run_native(*battle_desktop, expect=('battle desktop kernel/coordinator immutable ACK + original setter/command/target PASS',))


def test_battle_source_notifications_refuse_changed_instructions(battle_desktop):
    for case in range(18):
        run_native(*battle_desktop, case)


@pytest.mark.parametrize('scenario', ['target-cancel', 'target-wheel', 'ring', 'ring-wheel', 'hover'])
def test_battle_navigation(battle_desktop, scenario):
    run_native(*battle_desktop, scenario, expect=(f'{scenario} PASS',))


def test_sdl_battle_desktop(battle_desktop):
    sdl_flags()
    run_native(*battle_desktop, 'sdl', expect=('SDL queued LMB -> original Attack0 -> original target commit enemy202/count1 PASS',))


def sdl_host_fixture():
    window = (RUNTIME/'host/window/input.cpp').read_text()
    cycle = (RUNTIME/'core/host/window/input_cycle.inl').read_text()
    def section(source, start, stop, after=0):
        lo = source.index(start, after)
        return source[lo:source.index(stop, lo)]
    poll = cycle.index('void poll() {')
    route = window.index('static bool route_input(')
    fixture = (ROOT/'tests/input/battle_sdl_host.cpp').read_text()
    routes = {
        'REVOKE': section(window, 'void revoke_gameplay_actions() {', 'at1_host_input::PortGate g_port_gate'),
        'DRAIN': source_function(window, 'void drain_native_actions() {'),
        'TRACE': section(window, '#ifdef _WIN32\nstatic void trace_input(', 'static bool route_input('),
        'DEQUEUE': section(cycle, '#ifdef _WIN32', '        window_stage("handling a window event")', poll),
        'ADMIT': section(cycle, '        if ((desktop_input::desktop_event(e)', '        if (e.type == SDL_QUIT)', poll),
        'WINDOW': section(window, '#ifdef _WIN32', '    const auto cursor_pad =', route),
        'ROUTE': section(window, '    const bool menu_owned = system_controls_event(e)', '    if (e.type == SDL_CONTROLLERAXISMOTION)', route),
    }
    for marker, code in routes.items():
        token = '/* '+marker+' */'
        assert fixture.count(token) == 1
        fixture = fixture.replace(token, code)
    return fixture


def build_battle_desktop(tmp_path, sdl=None):
    assert os.environ.get('AGENT_OUT_DIR'), 'run through agent-storage'
    ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if ELF is None or not ELF.is_file():
        pytest.skip('private exact retail ELF unavailable; NOT native/game PASS')
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing Clang C++20 unavailable')
    transformed = fixture.battle_sources(ELF)
    u7, u34 = transformed['unit_0007.cpp'], transformed['unit_0034.cpp']
    ub = fixture.native_writer(transformed, ELF, 'unit_000B.cpp')
    # The same command boundaries run against the production kernel/coordinator.
    headers, bodies = fixture.command_slices(transformed, ELF, projection=ub)
    part, wrap = fixture.part, fixture.wrap
    start, end = bodies.index('void input_native(Cpu &c,'), bodies.index('void accepted_native(Cpu &c,')
    bodies = bodies[:start]+wrap('input_native', part(u7, 0x11e830, 0x11efbc))+bodies[end:]
    bodies += wrap('colored_project_native',part(ub,0x12cd90,0x12d158))
    headers = headers.replace('if(e==160){st16(c.r[4].w[0]+1026,c.r[5].w[0]);st16(c.r[4].w[0]+1024,c.r[6].w[0]);c.pc=c.r[31].w[0];return;}',
                              'if(e==160){init_native(c,0,d);return;}if(e==162){dimensions_native(c,0,d);return;}if(e==158){clear_native(c,0,d);return;}')
    lo, hi = headers.index('void unit_0090('), headers.index('void unit_0011(')
    headers = headers[:lo]+'''void unit_0090(Cpu &c,unsigned e,unsigned d){
 if(e==165){identity_native(c,0,d);return;}if(e==166){sincos_native(c,0,d);return;}if(e==173){rotate_native(c,0,d);return;}
 throw std::runtime_error("unselected matrix dependency");}
'''+headers[hi:]
    # Keep the independent complete matrix-unit pin beside the actual source.
    matrix = transformed['unit_0090.cpp']
    assert hashlib.sha256(matrix.encode()).hexdigest() == 'e16f360d3b543a198621b43c94260e583550931039251e07b4da9930d2a2e206'
    for name, text, lo, hi in [
        ('init_native', u7, 0x11f3fc, 0x11f420), ('dimensions_native', u7, 0x11f420, 0x11f540),
        ('clear_native', u7, 0x11f3d0, 0x11f3fc), ('identity_native', matrix, 0x341f68, 0x341f90),
        ('sincos_native', matrix, 0x341f90, 0x342008), ('rotate_native', matrix, 0x342158, 0x342200),
    ]:
        bodies += wrap(name, part(text, lo, hi))
    # Resolve the original constructors only in ring cases. Other selectors
    # continue to trap unexpected dependencies as in the isolated witnesses.
    decls = 'bool ring_navigation=false, target_wheel=false, forbid_target_commit=false;\n'
    for name, unit, entry, lo, hi in (
        ('move_native', '0007', 148, 0x11efbc, 0x11f31c),
        ('selector_ctor_native', '0007', 127, 0x11e6d4, 0x11e7ac),
        ('ring_ctor_native', '006E', None, 0x2b9a28, 0x2b9b50),
        ('icon_ctor_native', '006E', 127, 0x2b99f8, 0x2b9a28),
        ('animation_ctor_native', '000F', 138, 0x13ce0c, 0x13ce60),
    ):
        decls += f'void {name}(Cpu&,unsigned,unsigned);\n'
        bodies += wrap(name, part(transformed[f'unit_{unit}.cpp'], lo, hi))
        if entry is not None:
            marker = f'void unit_{unit}(Cpu &c,unsigned e,unsigned d){{'
            assert headers.count(marker) == 1
            headers = headers.replace(marker, marker + f'if(ring_navigation && e=={entry})return {name}(c,0,d);')
    target_unit = compilation('resource',elf=ELF).files['unit_0038.cpp'].decode()
    headers = headers.replace('void unit_0038(Cpu &c,unsigned e,unsigned)', 'void unit_0038(Cpu &c,unsigned e,unsigned d)')
    assert headers.count('if(e!=304)throw') == 1
    headers = headers.replace('if(e!=304)throw', """
 if(e==322)return target_input_native(c,0,d);
 if(target_wheel && (e==286 || e==279)){c.pc=c.r[31].w[0];return;}
 if(e==272)return target_query_native(c,0,d);
 if(e==294){
  if(forbid_target_commit)throw std::runtime_error("forbidden attack target commit");
  return target_commit_native(c,0,d);
 }
 if(e!=304)throw""")
    headers = headers.replace('if(e!=430)throw', 'if(e==429||e==447){c.pc=c.r[31].w[0];return;}if(e!=430)throw')
    for name,lo,hi in [('target_input_native',0x1e2704,0x1e2988),
                       ('target_query_native',0x1e2214,0x1e2228),('target_commit_native',0x1e2448,0x1e2468),
                       ('target_accept_native',0x1d14bc,0x1d15e8)]:
        bodies += wrap(name,part(u34 if name=='target_accept_native' else target_unit,lo,hi))
    extras = fixture.HARNESS[fixture.HARNESS.index('// Exact runtime cop.cpp'):fixture.HARNESS.index('}\nusing namespace ps2;')]
    constants = fixture.HARNESS[fixture.HARNESS.index('constexpr unsigned B='):fixture.HARNESS.index('bp::Bridge bridge')]
    definitions = fixture.HARNESS[fixture.HARNESS.index('void fixture('):fixture.HARNESS.index('bp::Event event(')]
    definitions = definitions.replace('bridge.reset();live={B,A,1,bp::Stage::command,true};env={11,7,true,true};', '')
    definitions = definitions.replace('click_pending=false;', '')
    decls += fixture.HARNESS[fixture.HARNESS.index('void setter_native'):fixture.HARNESS.index('int native_stage=')]
    decls += '\nvoid target_input_native(Cpu&,unsigned,unsigned);void target_query_native(Cpu&,unsigned,unsigned);void target_commit_native(Cpu&,unsigned,unsigned);void target_accept_native(Cpu&,unsigned,unsigned);\n'
    decls += '\nvoid init_native(Cpu&,unsigned,unsigned);void dimensions_native(Cpu&,unsigned,unsigned);void clear_native(Cpu&,unsigned,unsigned);\nvoid identity_native(Cpu&,unsigned,unsigned);void sincos_native(Cpu&,unsigned,unsigned);void rotate_native(Cpu&,unsigned,unsigned);\n'
    source = tmp_path/'battle-desktop.cpp'
    sdl_headers = ('#include "at1_host_input.hpp"\n#include "input_dispatcher.hpp"\n#include "presentation.hpp"\n' if sdl else '')
    harness = HARNESS.replace('/* SDL BATTLE HOST */', sdl_host_fixture()) if sdl else HARNESS
    source.write_text(sdl_headers+'#include "at1_primitive_source.hpp"\n'+DESKTOP_PREAMBLE+
                      '\nnamespace ps2{'+extras+'}\nusing namespace ps2;namespace bp=ps2::at1_battle_pointer;\nvoid check(bool b,const char*m){if(!b)throw std::runtime_error(m);}\n'+
                      constants+decls+'\nint native_stage=-1,draw_x=-1,draw_y=-1;\nauto ram(){return std::span<const std::uint8_t>(g_ram,kRamSize);}\n'+definitions+headers+bodies+harness)
    binary = tmp_path/'battle-desktop'
    sources = [source, *(ROOT/'native'/(n+'.cpp') for n in PC_DESKTOP_LINK_MODULES)]
    flags = ['-O1', *WARNINGS, *SECTIONS, '-pthread', '-Wno-unused-label', '-Wno-unused-parameter',
             '-Wno-misleading-indentation', '-Wno-unused-function',
             '-DAT1_KERNEL_CPP="'+str(RUNTIME/'core/runtime/src/ee/kernel.cpp')+'"']
    if 'clang' not in Path(shlex.split(cxx)[0]).name:
        flags.extend(('-Wno-attributes', '-Wno-class-memaccess'))
    if sdl:
        sources.append(RUNTIME/'host/keymap.cpp')
        flags.extend(('-DAT1_BATTLE_SDL_HOST', *sdl[0]))
    includes = (RUNTIME/'runtime/include', RUNTIME/'runtime/src', RUNTIME/'engine/include', RUNTIME/'host', ROOT/'native', ROOT/'tests')
    NativeProgram(tuple(sources), includes, tuple(flags), ('-Wl,--gc-sections', *(sdl[1] if sdl else ())),
                  compiler=cxx, compiler_env=None, sanitize_env='AT1_SYSTEM_MENU_SANITIZE', timeout=180).build(binary)
    return binary, ELF
