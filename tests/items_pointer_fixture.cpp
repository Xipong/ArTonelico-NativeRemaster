
#include "at1_items_pointer.hpp"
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
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
bool preempt(Cpu&) {throw std::runtime_error("unexpected preemption in bounded slice");}
}
using namespace ps2;
namespace rp=ps2::at1_items_pointer;
void check(bool v,const char *s) {if(!v) throw std::runtime_error(s);}
constexpr unsigned R=0x1900000,L=R+2688,G=L+16,SP=0x1e00000,SEL=G+58;
constexpr unsigned list_return=0x2c497c;
#include "input/list_selector_fixture.hpp"
void fixture(int mode=4,int count=16,int scroll=0) {
 std::memset(g_ram+R,0,29472);bridge.reset();
 check(bridge.lifetime(0x2c54a4,R),"original Items registered owner");
 st32(R+8,R);st32(R+1032,1);st32(R+20,0x2c48ec);st32(R+24,0x2c492c);st32(R+432,0x2c4aa4);
 st32(R+29432,0);st16(R+2556,0);st32(R+29436,104);
 seed_list(mode,count,scroll);
}
rp::Action handle(rp::Event e) {return bridge.handle(e,snapshot,bridge.binding(),ram(),{0x2c4ca8,R});}
void mapping() {
 Cpu c{};c.budget=1000000;c.r[17].w[0]=R;c.r[15].sd[0]=static_cast<std::int16_t>(ld16(G+1088));
 mapping_native(c,0,0);

}
unsigned read(unsigned original=0) {
 constexpr unsigned S=R-128;st32(S+32,0x31ade8);st32(S+48,0x2c490c);st32(S+72,0x13ccf8);
 return bridge.pressed_read(ram(),bridge.binding(),{0x11e870,SEL,S,0x1422b0},original);
}
int main(int argc,char **argv){try{
 check(argc==2,"ELF path");std::ifstream file(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(file)),{});
 check(elf.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
 for(int mode:{3,4})for(int scroll:{0,4}){
  fixture(mode,16,scroll);draw();auto saved=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
  auto a=handle(event(rp::EventKind::primary_down));check(a.item_id==10&&a.ordinal==scroll+1,"coordinate maps filtered item, not previous104");
  a=handle(event(rp::EventKind::primary_up));check(a.kind==rp::ActionKind::confirm,"native Items confirm request");
  check(std::equal(saved.begin(),saved.end(),g_ram),"semantic bridge does not write guest state");
  setter(a);mapping();check(ld32(R+29436)==10,"original source updates selected Item ID");
  st32(0xadea30,0x100);auto operand=read();check(operand==0x2000&&read()==0&&ld32(0xadea30)==0x100,"scoped single confirm, no global pad writes");
  Cpu c{};c.budget=1000000;c.r[4].w[0]=SEL;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
  extern unsigned fixture_operand;fixture_operand=operand;input_native(c,0,0);check(c.r[2].w[0]==1,"actual native selector accepts clicked Item");
 }
 // The displayed, populated category is replaced by an empty category.
 fixture(4, 0);
 check(bridge.empty_snapshot(ram(), 10, {0, 0, 640, 448, 1}, snapshot),
       "capture empty Items after populated category");
 check(handle(event(rp::EventKind::primary_down)).kind == rp::ActionKind::none,
       "empty category has no confirmable row");
 auto arm_empty_cancel = [&] {
   return bridge.cancel_input(event(rp::EventKind::cancel), snapshot, bridge.binding(), ram(), {0x2c4ca8, R});
 };
 constexpr unsigned stack = R - 128;
 st32(stack + 32, 0x31ade8);
 st32(stack + 48, 0x2c490c);
 st32(stack + 72, 0x13ccf8);
 auto cancel_operand = [&] {
   return bridge.pressed_read(ram(), bridge.binding(), {0x11e900, SEL, stack, 0x1422b0}, 0);
 };
 check(arm_empty_cancel() && cancel_operand() == 0x4000 && cancel_operand() == 0,
       "empty list permits one scoped Cancel");
 check(arm_empty_cancel(), "arm another empty list Cancel");
 st8(SEL + 1023, 1);
 check(cancel_operand() == 0, "changed empty selector invalidates pending Cancel");
 fixture();draw();auto wheel=bridge.scroll(event(rp::EventKind::move),1,snapshot,bridge.binding(),ram(),{0x2c4ca8,R});
 check(wheel.kind==rp::ActionKind::focus&&wheel.ordinal==1&&read()==0,"wheel never confirms");
  auto gap=event(rp::EventKind::move);gap.y=140;
  check(bridge.scroll(gap,1,snapshot,bridge.binding(),ram(),{0x2c4ca8,R}).ordinal==1,"wheel over gap between rows");
 check(bridge.scroll(event(rp::EventKind::move),-1,snapshot,bridge.binding(),ram(),{0x2c4ca8,R}).kind==rp::ActionKind::none,"wheel no wrap");
 auto outside=event(rp::EventKind::move);outside.x=600;
 check(bridge.scroll(outside,1,snapshot,bridge.binding(),ram(),{0x2c4ca8,R}).kind==rp::ActionKind::none,"wheel outside actual rows");
 fixture();draw();auto refuse=[&]{check(handle(event(rp::EventKind::primary_down)).kind==rp::ActionKind::none,"reject stale/foreign state");};
 st16(R,1);refuse();st16(R,0);st32(R+1032,2);refuse();st32(R+1032,1);
 st32(R+29432,1);refuse();st32(R+29432,0);st16(L+20416+2,104);refuse();
 // Items and Recipe use the same source list writer: hidden highlights have
 // subframe -1, the selected highlight has 0. A different subframe changes the
 // type25 atlas record, so the old presented rows cannot authorize input.
 for(int mode:{3,4}) {
  fixture(mode);draw();const auto row=ld32(G)+(ld32(G+44)+1)*48;
  check(static_cast<std::int16_t>(ld16(row+8))==-1,"retail hid the unselected Items highlight");
  st16(row+8,3);
  check(handle(event(rp::EventKind::move)).kind==rp::ActionKind::none,"changed Items subframe allowed stale focus");
  check(!bridge.cancel_input(event(rp::EventKind::cancel),snapshot,bridge.binding(),ram(),{0x2c4ca8,R}),
        "changed Items subframe allowed stale cancel");
  fixture(mode);draw();handle(event(rp::EventKind::primary_down));auto click=handle(event(rp::EventKind::primary_up));
  setter(click);mapping();st16(row+8,3);
  check(read()==0,"changed Items subframe allowed stale confirm");
  fixture(mode);draw();st8(G+2212,64);
  check(handle(event(rp::EventKind::move)).kind==rp::ActionKind::none &&
        !bridge.cancel_input(event(rp::EventKind::cancel),snapshot,bridge.binding(),ram(),{0x2c4ca8,R}),
        "transient Items list retained settled input");
 }
 fixture();draw();handle(event(rp::EventKind::primary_down));auto a=handle(event(rp::EventKind::primary_up));setter(a);check(read()==0,"confirm waits for original ID consumer");
 fixture();draw();handle(event(rp::EventKind::primary_down));a=handle(event(rp::EventKind::primary_up));setter(a);mapping();st16(R,1);check(read()==0,"nested Item use dialog cannot consume parent pulse");
 fixture();st16(L+21554,0);st8(SEL+1,1);draw();handle(event(rp::EventKind::primary_down));check(handle(event(rp::EventKind::primary_up)).kind==rp::ActionKind::none,"ineligible item cannot confirm");
 fixture();draw();auto old=bridge.binding();bridge.lifetime(0x2c54bc,R);check(!bridge.begin_draw(old,11,{0,0,640,448,1}),"stack owner retirement");
 bridge.lifetime(0x2c54a4,R);check(bridge.binding().generation!=old.generation,"stack reuse gets new generation");
 std::cout<<"Items source bridge PASS: real generic list geometry/setter/ID mapping/selector; no live game\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
