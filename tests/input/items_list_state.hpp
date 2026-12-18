#pragma once

#include "at1_items_pointer.hpp"
using namespace ps2;
using ee_fixture::check;
namespace rp=ps2::at1_items_pointer;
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
