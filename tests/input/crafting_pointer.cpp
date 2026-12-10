#include "at1_crafting_pointer.hpp"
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
int dispatched_id = -1, drawn_x, drawn_y, fixture_ui_result = -1, freed_count, crafted_id = -1;
std::vector<int> native_calls;

void crafting_call(ps2::Cpu& c, unsigned pc, unsigned) {
    constexpr unsigned owner = 0x1900000;
    switch (pc) {
    case 0x2bf5dc: case 0x2bedf4: case 0x2bf414: return; // End of a selected handler.
    case 0x146a30: break; // Sound
    case 0x2bf4ec: dispatched_id = c.r[4].w[0]; break;
    case 0x108588: native_calls.push_back(108588); break;
    case 0x12a6a0: native_calls.push_back(12); break;
    case 0x12b0ac: native_calls.push_back(13); break;
    case 0x119060: drawn_x = c.r[6].w[0]; drawn_y = c.r[7].w[0]; break;
    case 0x100388:
        if (c.r[4].w[0] != 16 || c.r[5].w[0] != 0x2f630) throw std::runtime_error("allocation contract");
        native_calls.push_back(1);
        ps2::set32(c.r[2], owner);
        break;
    case 0x13cb48:
        if (c.r[4].w[0] != owner || c.r[5].w[0] != owner || c.r[6].w[0] != 12 ||
            c.r[7].w[0] != 0x312904 || c.r[8].w[0] != 0x312b90 ||
            c.r[9].w[0] != 0x312c28 || c.r[10].w[0] != 0x312c48)
            throw std::runtime_error("real kind12 callbacks");
        native_calls.push_back(2);
        break;
    case 0x3172bc: native_calls.push_back(3); ps2::set32(c.r[2], fixture_ui_result); break;
    case 0x1003c0:
        if (c.r[4].w[0] != owner) throw std::runtime_error("free owner");
        ++freed_count;
        native_calls.push_back(4);
        break;
    case 0x148e20: native_calls.push_back(5); break;
    case 0x149100: native_calls.push_back(6); break;
    case 0x196030: native_calls.push_back(7); crafted_id = c.r[4].w[0]; break;
    default: throw std::runtime_error("unexpected menu call " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}
#include "fixture.hpp"
using namespace crafting;
#endif
using namespace ps2::at1_crafting_pointer;
void check(bool v,const char *why) {if(!v) throw std::runtime_error(why);}
#include "selector_inputs.hpp"
using namespace mf;
[[maybe_unused]] constexpr unsigned SP=0x1e00000;
std::vector<std::uint8_t> ram(32u*1024u*1024u);
void w16(unsigned a,unsigned v) {ram.at(a)=v;ram.at(a+1)=v>>8;}
void w32(unsigned a,unsigned v) {w16(a,v);w16(a+2,v>>16);}
unsigned r16(unsigned a) {return ram.at(a)|(unsigned(ram.at(a+1))<<8);}
Binding binding{N,7,1,Consumer::main_menu,true};
DrawCapture draw{0x2bee10,N,DS,10};
SelectorCall call{0x11e830,N+28,IS,0x2bec6c};
Viewport view{240,0,1440,1080,1};
void fixture(int mode=1,bool craft=true,bool extra=true) {
    std::fill(ram.begin(),ram.end(),0);
    binding.mode=mode;
    mf::build(ram, w16, w32, mode, craft, extra);
}
Event event(EventKind k,int row=1) {
 return {k,view.left+40.0/640*view.width,(50+row*26+5.0)/448*view.height,10,1};
}
Snapshot capture(Bridge &b) {Snapshot s;check(b.capture(ram,binding,draw,view,s),"capture");return s;}
int main() {try {
 Bridge b(retail_sha256);fixture();auto s=capture(b);
 check(s.count==6&&s.selected==0&&s.items[1].action_id==14&&s.items[1].source==0xa29410,"native ID14 not ordinal14");
 check(s.items[1].rect.top==76&&s.items[1].rect.right==225,"source-derived postrender bounds");
 auto before=ram;auto a=b.handle(event(EventKind::move),s,binding,ram,call);
 check(a.kind==ActionKind::focus&&a.ordinal==1&&a.action_id==14&&r16(N+1058)==1&&!a.pressed_mask,"hover focuses clicked native row");
 before[N+1058]=1;check(ram==before,"hover changed non-focus state");
 b.handle(event(EventKind::primary_down),s,binding,ram,call);
 a=b.handle(event(EventKind::primary_up),s,binding,ram,call);
 check(a.kind==ActionKind::confirm&&a.pressed_mask==0x2000&&a.selector==N+28,"original-selector intent");
 check(b.handle(event(EventKind::primary_up),s,binding,ram,call).kind==ActionKind::none,"duplicate confirm");
 auto refuse=[&](Event e,Binding live,SelectorCall c) {
  auto old=ram;check(b.handle(e,s,live,ram,c).kind==ActionKind::none,"expected refusal");
  check(ram==old,"refusal mutated RAM");
 };
 auto e=event(EventKind::move);e.x=20;refuse(e,binding,call);
 e=event(EventKind::move);e.x=view.left+225.0/640*view.width;refuse(e,binding,call);
 e=event(EventKind::move);e.y=(50+s.count*26.0)/448*view.height;refuse(e,binding,call);
 e=event(EventKind::move);e.x=std::numeric_limits<double>::quiet_NaN();refuse(e,binding,call);
 e=event(EventKind::move);e.frame=9;refuse(e,binding,call);
 e=event(EventKind::move);e.viewport_revision=2;refuse(e,binding,call);
 auto expired=binding;++expired.generation;refuse(event(EventKind::move),expired,call);
 expired=binding;expired.active=false;refuse(event(EventKind::move),expired,call);
 auto other=call;other.selector+=2;refuse(event(EventKind::move),binding,other);
 other=call;other.return_pc=0;refuse(event(EventKind::move),binding,other);
 other=call;other.stack-=16;refuse(event(EventKind::move),binding,other);
 b.handle(event(EventKind::primary_down),s,binding,ram,call);b.cancel();refuse(event(EventKind::primary_up),binding,call);
 b.handle(event(EventKind::primary_down),s,binding,ram,call);refuse(event(EventKind::primary_up,2),binding,call);
 b.handle(event(EventKind::primary_down),s,binding,ram,call);refuse(event(EventKind::primary_down),binding,call);
 refuse(event(EventKind::primary_up),binding,call);
 // A source-proven list can survive frame changes, not geometry or item remapping.
 b.handle(event(EventKind::primary_down),s,binding,ram,call);s.frame=11;
 e=event(EventKind::primary_up);e.frame=11;
 check(b.handle(e,s,binding,ram,call).kind==ActionKind::confirm,"cross-frame native lifetime");s.frame=10;
 b.handle(event(EventKind::primary_down),s,binding,ram,call);ram[0xd06070]=0;
 refuse(event(EventKind::primary_up),binding,call);fixture();s=capture(b);
 // Press on recipe-entry row1, rebuild the same owner with row1 now Install: never confirm it.
 b.handle(event(EventKind::primary_down),s,binding,ram,call);fixture(1,false);s=capture(b);
 refuse(event(EventKind::primary_up),binding,call);
 fixture();s=capture(b);ram[N+29]=0;refuse(event(EventKind::move),binding,call);
 s=capture(b);refuse(event(EventKind::move),binding,call);
 fixture();ram[N+29]=1;s=capture(b);b.handle(event(EventKind::primary_down),s,binding,ram,call);
 refuse(event(EventKind::primary_up),binding,call); // selectable != confirmable
 fixture();s=capture(b);w16(N+1082,15);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(N+1120+8+4,0xa29420);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(N+1076,0x3f000000);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(T+16,200);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(IS,0x313424);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);Bridge wrong("other ELF");before=ram;
 check(wrong.handle(event(EventKind::move),s,binding,ram,call).kind==ActionKind::none&&ram==before,"ELF refusal");
 auto rejected=[&](Binding bb,DrawCapture dd,Viewport vv) {
  Snapshot out=s;check(!b.capture(ram,bb,dd,vv,out)&&out.count==0,"bad capture kept stale snapshot");
 };
 auto bb=binding;bb.consumer=Consumer::recipe;rejected(bb,draw,view);
 bb=binding;bb.consumer=Consumer::unsupported;rejected(bb,draw,view);
 bb=binding;bb.generation=0;rejected(bb,draw,view);
 bb=binding;bb.mode=3;rejected(bb,draw,view);
 bb=binding;bb.menu=0xfffffff0;rejected(bb,draw,view);
 auto dd=draw;dd.pc=0;rejected(binding,dd,view);
 dd=draw;dd.stack=0xfffffff0;rejected(binding,dd,view);
 auto vv=view;vv.width=0;rejected(binding,draw,vv);
 w32(DS+88,0x313d44);rejected(binding,draw,view);fixture();
 w16(DS+6,24);rejected(binding,draw,view);fixture();
 w16(N+1058,6);rejected(binding,draw,view);fixture();
 w32(N+12,9);rejected(binding,draw,view);fixture();
 w16(N+1052,7);rejected(binding,draw,view);fixture();
 w32(N+24,0xffffffff);rejected(binding,draw,view);fixture();
 w32(N+4,35);rejected(binding,draw,view);fixture();
 ram[N+1070]=127;rejected(binding,draw,view);fixture();
 Snapshot out;check(!b.capture(std::span<const std::uint8_t>(ram.data(),100),binding,draw,view,out),"short RAM");
 for(int mode:{0,1,2}) for(bool craft:{false,true}) for(bool extra:{false,true}) {
  fixture(mode,craft,extra);s=capture(b);
  bool found=false;for(int i=0;i<s.count;++i) if(s.items[i].action_id==14) found=true;
  check(found==(mode!=0&&craft),"builder guard variants");
 }
 fixture(2,true,false);s=capture(b);
 check(s.items[0].action_id==14&&s.items[0].rect.top==50,"filtered native ID14 moves to row0");
 // Cancel has its own validation API and never changes focus/arms a click.
 fixture();s=capture(b);auto before_cancel=ram;
 check(b.cancel_input(event(EventKind::cancel),s,binding,ram,call),"source cancel admitted");
 check(ram==before_cancel,"cancel changed RAM");
 w16(N+1064,0x300);check(!b.cancel_input(event(EventKind::cancel),s,binding,ram,call),"cancel permission removed");
 fixture();s=capture(b);w16(N+1058,1);check(!b.cancel_input(event(EventKind::cancel),s,binding,ram,call),"cancel stale focus");
 fixture();s=capture(b);auto bad=call;bad.return_pc+=4;check(!b.cancel_input(event(EventKind::cancel),s,binding,ram,bad),"cancel wrong caller");
 auto generation=binding;generation.generation++;check(!b.cancel_input(event(EventKind::cancel),s,generation,ram,call),"cancel reused owner");
 auto revision=event(EventKind::cancel);revision.viewport_revision++;check(!b.cancel_input(revision,s,binding,ram,call),"cancel stale viewport");
#ifdef AT1_NATIVE
 fixture();s=capture(b);b.cancel();b.handle(event(EventKind::primary_down),s,binding,ram,call);
 a=b.handle(event(EventKind::primary_up),s,binding,ram,call);
 std::memcpy(ps2::g_ram,ram.data(),ram.size());
 ps2::Cpu c{};c.budget=1000000;c.r[4].w[0]=N+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 ps2::st32(0xadea30,a.pressed_mask);native_confirm(c);
 check(c.r[2].w[0]==1&&c.pc==0x11111110,"original native accepted selected cell");
 c.r[18].w[0]=N;c.r[29].w[0]=N;native_result(c);
 check(dispatched_id==14&&c.pc==0x2bf5dc,"ORIGINAL main consumer dispatched ID14, not previous17");
 // Native disabled bit rejects independently, even if a caller supplied confirm.
 ps2::st8(N+29,1);c={};c.budget=1000000;c.r[4].w[0]=N+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 native_confirm(c);check(c.r[2].w[0]==3,"native disabled confirm guard preserved");
 // Original Cross path returns2, then exact main consumer executes original cleanup.
 ps2::st32(0xadea30,0x4000);c={};c.budget=1000000;c.r[4].w[0]=N+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 native_confirm(c);check(c.r[2].w[0]==2,"original native cancel");
 dispatched_id=-1;native_calls.clear();c.r[29].w[0]=N;c.r[22].w[0]=1;
 ps2::st64(N+44848-8,0x22222220);native_result(c);
 check(dispatched_id==-1&&c.pc==0x22222220&&c.r[29].w[0]==N+44848&&c.r[2].w[0]==1,"original main cancel unwind");
 check(native_calls==std::vector<int>({108588,12,13}),"main native cleanup sequence");
 ps2::Cpu g{};g.budget=1000000;g.r[16].w[0]=N;g.r[17].w[0]=1;g.r[19].w[0]=26;
 native_geometry(g);check(drawn_x==s.items[1].rect.left&&drawn_y==s.items[1].rect.top,"actual row arithmetic");
 // Actual action14 entry -> allocation/register -> UI external endpoint -> free ->
 // original result wrapper. UI return is a CONTROLLED BOUNDARY, not a crafted recipe.
 for(int result:{-1,37}) {
  fixture_ui_result=result;freed_count=0;crafted_id=-1;native_calls.clear();
  c={};c.budget=1000000;c.r[29].w[0]=SP;c.r[31].w[0]=0x33333330;
  native_entry(c);
  check(freed_count==1&&c.pc==0x2bf414,"actual crafting allocation freed before handoff");
  check(c.r[2].w[0]==unsigned(result==-1?0:1),"actual crafting wrapper outcome");
  check(crafted_id==(result==-1?-1:37),"native result passed to original196030 only when not-1");
  check(native_calls==(result==-1?std::vector<int>{1,2,3,4,5,6}:std::vector<int>{1,2,3,4,5,7}),"craft native cleanup/prep/consumer order");
 }
 std::cout<<"exact AOT main selection + native disabled/cancel/cleanup + crafting entry/result boundary PASS\n";
#endif
 std::cout<<"main-menu pointer contract; recipe consumer refused PASS\n";return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
