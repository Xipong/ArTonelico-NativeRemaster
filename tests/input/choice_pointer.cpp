#include "at1_pointer.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#ifdef AT1_NATIVE
#include "ps2/generated.hpp"
#include "fixtures/ee_ram_only.hpp"
namespace ps2 {
bool preempt(Cpu&) { throw std::runtime_error("preempt"); }
}
int drawn_x, drawn_y;
void choice_call(ps2::Cpu& c, unsigned pc, unsigned) {
    if (pc == 0x2bedf4) return;
    if (pc != 0x119060) throw std::runtime_error("unexpected choice call " + std::to_string(pc));
    drawn_x = c.r[6].w[0];
    drawn_y = c.r[7].w[0];
    c.pc = c.r[31].w[0];
}
#include "fixture.hpp"
using namespace choice;
#endif
using namespace ps2::at1_pointer;
void check(bool v,const char *why) {if(!v) throw std::runtime_error(why);}
std::vector<std::uint8_t> ram(32u*1024u*1024u);
#include "selector_inputs.hpp"
using namespace ef;
constexpr unsigned SP=0x1e00000;
void w16(unsigned a,unsigned v) {ram.at(a)=v;ram.at(a+1)=v>>8;}
void w32(unsigned a,unsigned v) {w16(a,v);w16(a+2,v>>16);}
unsigned r16(unsigned a) {return ram.at(a)|(unsigned(ram.at(a+1))<<8);}
Binding binding{D,7,0};
Viewport view{240,0,1440,1080,1}; // explicit 4:3 letterbox, native 640x448
DrawCapture draw{0x2bee10,M,SP,10};
void fixture() {
    std::fill(ram.begin(),ram.end(),0);
    ef::build(ram, w16, w32, SP);
}
Event event(EventKind kind,int row=2) {
 return {kind,view.left+110.0/640*view.width,(240+row*26+5.0)/448*view.height,10,1};
}
Snapshot capture(Bridge &b) {Snapshot s;check(b.capture(ram,binding,draw,view,s),"capture");return s;}
int main() {try {
 fixture();Bridge b(retail_sha256);auto s=capture(b);
 check(s.count==3&&s.selected==0&&s.items[2].rect.top==292,"native row geometry");
 auto before=ram;auto a=b.handle(event(EventKind::move),s,binding,ram,M+28);
 check(a.kind==ActionKind::focus&&a.item==2&&a.pressed_mask==0&&r16(M+1058)==2,"coordinate hover focus");
 before[M+1058]=2;check(ram==before,"hover changed non-focus state");
 a=b.handle(event(EventKind::primary_down),s,binding,ram,M+28);check(a.kind==ActionKind::focus,"down");
 a=b.handle(event(EventKind::primary_up),s,binding,ram,M+28);
 check(a.kind==ActionKind::confirm&&a.item==2&&a.pressed_mask==0x2000,"clicked exact option");
 check(b.handle(event(EventKind::primary_up),s,binding,ram,M+28).kind==ActionKind::none,"duplicate release");
 // Press/release may cross presented frames without crossing object/viewport lifetime.
 b.handle(event(EventKind::primary_down,1),s,binding,ram,M+28);s.frame=11;
 auto up=event(EventKind::primary_up,1);up.frame=11;
 check(b.handle(up,s,binding,ram,M+28).kind==ActionKind::confirm,"cross-frame click");
 s.frame=10;
 auto refuse=[&](Event e,Binding live,unsigned selector) {
  auto old=ram;check(b.handle(e,s,live,ram,selector).kind==ActionKind::none,"expected refusal");
  check(old==ram,"refused input mutated RAM");
 };
 auto e=event(EventKind::move);e.x=20;refuse(e,binding,M+28); // black bar
 b.handle(event(EventKind::primary_down),s,binding,ram,M+28);
 e=event(EventKind::primary_up);e.x=view.left+500.0/640*view.width;
 refuse(e,binding,M+28); // inside viewport, OUTSIDE native menu: no global confirm
 e=event(EventKind::move);e.x=std::numeric_limits<double>::quiet_NaN();refuse(e,binding,M+28);
 e=event(EventKind::move);e.frame=9;refuse(e,binding,M+28);
 e=event(EventKind::move);e.viewport_revision=2;refuse(e,binding,M+28);
 auto expired=binding;++expired.generation;refuse(event(EventKind::move),expired,M+28);
 refuse(event(EventKind::move),binding,M+30);
 b.handle(event(EventKind::primary_down,0),s,binding,ram,M+28);
 refuse(event(EventKind::primary_up,1),binding,M+28);
 b.handle(event(EventKind::primary_down),s,binding,ram,M+28);
 b.cancel();refuse(event(EventKind::primary_up),binding,M+28);
 // Same numerical widget address, changed source item: no stale choice confirmation.
 w32(D+0x5828+2*32+4,D+0x1234);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);ram[M+30]=0;refuse(event(EventKind::move),binding,M+28);
 s=capture(b);refuse(event(EventKind::move),binding,M+28); // disabled row
 fixture();ram[M+30]=1;s=capture(b);
 check(b.handle(event(EventKind::primary_down),s,binding,ram,M+28).kind==ActionKind::focus,"selectable but unconfirmable focus");
 refuse(event(EventKind::primary_up),binding,M+28); // native bit 1 is independent
 fixture();s=capture(b);w32(M+1076,0x3f000000);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);ram[D+1110]=0;refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);w32(M+4,101);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);w32(M+24,0xffffffff);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);Bridge wrong("wrong");auto old=ram;
 check(wrong.handle(event(EventKind::move),s,binding,ram,M+28).kind==ActionKind::none&&ram==old,"ELF gate");
 Snapshot out=s;auto invalid=draw;invalid.pc=0;
 check(!b.capture(ram,binding,invalid,view,out)&&out.count==0,"old snapshot escaped refusal");
 auto non_evd=binding;non_evd.group=-2;check(!b.capture(ram,non_evd,draw,view,out),"non-EVD admitted");
 auto over=binding;over.descriptor=0xfffffff0;check(!b.capture(ram,over,draw,view,out),"address wrap");
 check(!b.capture(std::span<const std::uint8_t>(ram.data(),100),binding,draw,view,out),"short RAM");
 w32(M+12,10);check(!b.capture(ram,binding,draw,view,out),"unterminated ten-slot group");
 fixture();w32(M+8,400);check(!b.capture(ram,binding,draw,view,out),"offscreen list admitted");
 fixture();w32(T+16,200);check(!b.capture(ram,binding,draw,view,out),"stale template bounds");
#ifdef AT1_NATIVE
 // Real translated confirm and EVD-result consumers; no game/window/audio run.
 fixture();s=capture(b);b.handle(event(EventKind::primary_down),s,binding,ram,M+28);
 a=b.handle(event(EventKind::primary_up),s,binding,ram,M+28);
 std::memcpy(ps2::g_ram,ram.data(),ram.size());
 ps2::Cpu c{};c.budget=1000000;c.r[4].w[0]=M+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 ps2::st32(0xadea30,a.pressed_mask); // exact native pressed-edge word
 native_confirm(c);check(c.r[2].w[0]==1&&c.pc==0x11111110,"real native confirm route");
 c.r[17].w[0]=D;c.r[29].w[0]=SP;ps2::st64(SP+64,0x22222220);
 native_result(c);check(c.r[2].w[0]==2&&c.pc==0x22222220,"native returned clicked ordinal, not old zero");
 check(r16(M+1058)==2,"fixture current item");
 ps2::Cpu geometry{};geometry.budget=1000000;geometry.r[16].w[0]=M;
 geometry.r[17].w[0]=2;geometry.r[19].w[0]=26;
 native_geometry(geometry,0,0);
 check(drawn_x==s.items[2].rect.left&&drawn_y==s.items[2].rect.top,"real row origin matches hit rectangle");
 std::cout<<"native row geometry + confirm + original EVD result consumer PASS\n";
#endif
 std::cout<<"pointer contract PASS\n";return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
