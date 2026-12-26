#include "at1_shop_pointer.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_shop_pointer {
using Ram = SourceRamView;
bool read_list(Ram ram, Binding b, LiveList &s, bool) {
    if (!owns(ram,b,Widget::list)) return false;
    const unsigned o=b.owner,g=o+2224;
    if (ram.u32(o+12)!=0x2dbaf0 || ram.u32(o+16)!=0x2dbb7c || ram.u32(o+20)!=0x2dbba0 ||
       ram.u32(o+32+b.phase*4)!=(b.phase==3?0x2dc1b0u:0x2dcc7cu) ||
       ram.u32(o+432+b.phase*4)!=(b.phase==3?0x2dc1f0u:0x2dcc9cu)) return false;
    s.binding=b;
    s.mode=5;
    s.count=ram.s16(g+68526);
    constexpr unsigned table=0x429510,highlight=72;
    if (s.count<1 || s.count>566 || ram.u32(g)!=table || ram.u32(g+16)!=6 ||
        ram.u32(g+20)!=13 || ram.u32(g+28)!=13 || ram.u32(g+32)!=5 ||
        ram.u32(g+36)!=g+2288 || ram.u32(g+40)!=4 || ram.u32(g+44)!=highlight ||
        !::at1::source_ui::item_list::read_page(ram,g,s,5)) return false;
    s.layout[0]=table;
    s.layout[6]=highlight;
    if (!ram.range(table+highlight*48,5*48)) return false;
    for (int i=0;i<5;++i) {
        const auto a=table+(highlight+i)*48;
        if (ram.s16(a+12)!=11 || ram.s16(a+4)!=0 || ram.s16(a+6)!=24+54*i ||
            ram.u32(a)!=0x411570 || ram.u32(a+16)!=271 || ram.u32(a+20)!=44) return false;
    }
    const auto count = static_cast<unsigned>(s.count);
    s.records = {ram.read(o + 63376, 2 * count), ram.read(g + 58, count), {},
                 ram.read(g + 2288, 104 * count)};
    return true;
}
bool Bridge::active(Ram ram) const {
    LiveList state{};
    return supported_ && read_list(ram,live_,state) && state.records.valid();
}
bool valid_update(Binding live,Update call) {
    return call.pc==(live.phase==3 ? 0x2dc1f0u : 0x2dcc9cu) &&
        call.return_pc==0x13cd18 && std::uint64_t(call.stack)+48==live.stack;
}
bool selector_ready(Ram ram,Binding live,Read read,const LiveList &,bool,unsigned original) {
    return !original && ram.range(read.stack,80) && std::uint64_t(read.stack)+128==live.stack &&
        ram.u32(read.stack+32)==0x2e62c0 &&
        ram.u32(read.stack+48)==(live.phase==3 ? 0x2dc208u : 0x2dccb4u) &&
        ram.u32(read.stack+72)==0x13cd18;
}
} // namespace ps2::at1_shop_pointer

namespace ps2::at1_shop_pointer {
namespace {
bool quantity_state(Ram r,Binding b,QuantitySnapshot &s) {
 if(!owns(r,b,Widget::quantity) || !r.range(0x428490,480) || !r.range(0x56e288,8) ||
    !r.range(0x412454,20) || !r.range(0xa7a78c,4))return false;
 const auto o=b.owner,q=o+73360,n=q+48;
 if(r.u32(o+432+b.phase*4)!=(b.phase==6?0x2dc5e8u:0x2dcf9cu))return false;
 const int count=int(r.u32(n+4)),low=int(r.u32(n+8)),high=int(r.u32(n+12));
 if((r.u32(n)&5)!=5||!(r.u32(q+84)&0x10000)||!(r.u32(q+84)&0x20000)||
    low<1||high>99||low>count||count>high||r.u32(n+16)!=1||r.s16(q+80)!=count||
    r[q+40]!=128||r.s16(q+4)<0||r.s16(q+6)<0||r.s16(q+4)+286>640||r.s16(q+6)+55>448)return false;
 if((r.u32(0xa7a78c)&0x7fffffff)||r.u32(0x56e288)!=0x3f800000||r.u32(0x56e28c)!=0x3f800000||r.s16(0x412454+10)!=15||r.s16(0x412454+12)!=22||r.s16(0x412454+16)||r.s16(0x412454+18))return false;
 // Exact retail arrows and numeric highlight, not a fabricated full-screen hit area.
 for(unsigned i:{1u,4u,5u}) {
  const auto a=0x428490+i*48;
  if(r.s16(a+8)||r.s16(a+4)!=(i==1?6:i==4?13:87)||r.s16(a+6)!=(i==1?11:18)||
     r.u16(a+12)!=(i==1?11:i==4?0:3)||r.u32(a)!=(i==1?0x411570u:0x412454u))return false;
 }
 if(r.u32(0x4284c0+16)!=103||r.u32(0x4284c0+20)!=34||r.u32(0x428640))return false;
 s.binding=b;std::ranges::copy(r.read(q,88),s.widget.begin());
 if(!read_item(r,o,s.item))return false;
 const int x=r.s16(q+4),y=r.s16(q+6);
 const auto rect=[&](unsigned i,int w,int h) {
  const auto a=0x428490+i*48;
  const int left=x+r.s16(a+4),top=y+r.s16(a+6);
  return Rect{left,top,left+w,top+h};
 };
 s.panel=rect(1,int(r.u32(0x4284c0+16)),int(r.u32(0x4284c0+20)));
 const int arrow_w=r.s16(0x412454+10),arrow_h=r.s16(0x412454+12);
 s.decrement=rect(4,arrow_w,arrow_h);
 s.increment=rect(5,arrow_w,arrow_h);
 return true;
}
bool quantity_identity(const QuantitySnapshot &a,const QuantitySnapshot &b) {
 return a.binding==b.binding && a.widget==b.widget && a.item==b.item &&
        a.panel==b.panel && a.decrement==b.decrement && a.increment==b.increment;
}
}
bool quantity_matches(Ram r,const QuantitySnapshot&p){QuantitySnapshot s{};return quantity_state(r,p.binding,s)&&quantity_identity(p,s);}
bool same_surface(const QuantitySnapshot&a,const QuantitySnapshot&b){return quantity_identity(a,b)&&a.viewport == b.viewport;}
void QuantityBridge::cancel(){drawing_=seen_=failed_=false;staged_={};}
bool QuantityBridge::begin(Ram r,Binding b,std::uint64_t f,Viewport v,unsigned object,unsigned caller){
 cancel();if(!supported_||!f||!::at1::ui_coordinates::source::valid(v)||object!=b.owner+73360||caller!=0x2dbce0||!quantity_state(r,b,staged_))return false;
 staged_.frame=f;staged_.viewport=v;drawing_=true;return true;
}
bool QuantityBridge::row(Ram r,unsigned sp,unsigned descriptor){
 if(!drawing_||failed_)return false;
 auto fail=[&]{failed_=true;return false;};
 if(seen_||descriptor!=0x4284c0||!r.range(sp,2320)||!quantity_matches(r,staged_)||
    r.u32(sp+2216)!=0x1163f4||r.u32(sp+2256)!=0x11907c||r.u32(sp+2272)!=0x309578||
    r.u32(sp+2232)!=staged_.binding.owner+73360||r.u32(sp+2312)!=0x2dbce0)return fail();
 namespace ui=::at1::ui_coordinates::source;
 const auto p=sp+272;
 const auto panel=staged_.panel;
 if(r.u32(p)!=0x411570 || r.u32(p+4)!=unsigned((panel.left+ui::gs_origin_x)*ui::gs_units) ||
    r.u32(p+8)!=unsigned((panel.top+ui::gs_origin_y)*ui::gs_units) ||
    r.u32(p+12)!=unsigned((panel.right-panel.left)*ui::gs_units) ||
    r.u32(p+16)!=unsigned((panel.bottom-panel.top)*ui::gs_units))return fail();
 seen_=true;return true;
}
bool QuantityBridge::finish(Ram r,unsigned sp,unsigned object,QuantitySnapshot&out){
 out={};const bool was=drawing_;drawing_=false;
 if(!was||failed_||!seen_||object!=staged_.binding.owner+73360||!r.range(sp,32)||r.u32(sp+24)!=0x2dbce0||!quantity_matches(r,staged_))return false;
 out=staged_;return true;
}
unsigned QuantityBridge::direction(Ram r,const QuantitySnapshot&p,double x,double y,int action,std::uint64_t revision)const{
 if(!supported_||revision!=p.viewport.revision||!::at1::ui_coordinates::source::valid(p.viewport)||!std::isfinite(x)||!std::isfinite(y)||!quantity_matches(r,p))return 0;
 namespace ui=::at1::ui_coordinates::source;
 const auto point=ui::to_logical(p.viewport,{x,y});
 const auto hit=[&](Rect a){return ui::contains(a,point);};
 if(action)return hit(p.panel)?(action>0?0x20:0x80):0;
 return hit(p.decrement)?0x80:hit(p.increment)?0x20:0;
}
}
