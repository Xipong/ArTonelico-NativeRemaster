#include "at1_shop_pointer.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_shop_pointer {
namespace {
using Ram = std::span<const std::uint8_t>;
bool fits(Ram r, std::uint32_t p, std::uint32_t n) { return p <= r.size() && n <= r.size()-p; }
unsigned u16(Ram r, unsigned p) { return r[p] | (unsigned(r[p+1])<<8); }
int s16(Ram r, unsigned p) { return static_cast<std::int16_t>(u16(r,p)); }
unsigned u32(Ram r, unsigned p) { return u16(r,p) | (u16(r,p+2)<<16); }
bool viewport(Viewport v) {
    return v.revision && std::isfinite(v.left) && std::isfinite(v.top) &&
        std::isfinite(v.width) && std::isfinite(v.height) && v.width>0 && v.height>0;
}
bool same_view(Viewport a, Viewport b) {
    return a.revision==b.revision && a.left==b.left && a.top==b.top && a.width==b.width && a.height==b.height;
}
bool state(Ram ram, Binding b, Snapshot &s) {
    if (!b.active || !b.generation || !b.scope || !b.stack || (b.stack&15) ||
        (b.owner&15) || !b.owner || b.owner>0x2000000-73584 || !fits(ram,b.owner,73584) || (b.phase!=3 && b.phase!=10)) return false;
    const unsigned o=b.owner,g=o+2224;
    if(u16(ram,o)!=b.phase || u16(ram,o+2)!=b.phase || (u32(ram,o+4)&1) || u32(ram,o+8)!=o ||
       u16(ram,o+1038)!=b.shop_id || u32(ram,o+28)!=17 ||
       u32(ram,o+12)!=0x2dbaf0 || u32(ram,o+16)!=0x2dbb7c ||
       u32(ram,o+20)!=0x2dbba0 || u32(ram,o+24)!=0x2dbba8 ||
       u32(ram,o+32+b.phase*4)!=(b.phase==3?0x2dc1b0u:0x2dcc7cu) ||
       u32(ram,o+432+b.phase*4)!=(b.phase==3?0x2dc1f0u:0x2dcc9cu)) return false;
    s.binding=b;s.count=s16(ram,g+68526);
    if(s.count<1 || s.count>566 || u32(ram,g)!=0x429510 || u32(ram,g+12)!=5 ||
       u32(ram,g+16)!=6 || u32(ram,g+20)!=13 || u32(ram,g+24)!=unsigned(s.count) ||
       u32(ram,g+28)!=13 || u32(ram,g+32)!=5 || u32(ram,g+36)!=g+2288 ||
       u32(ram,g+40)!=4 || u32(ram,g+44)!=72 || s16(ram,g+1082)!=s.count ||
       s16(ram,g+1084)!=1 || s16(ram,g+1086)!=0 || s16(ram,g+1090)!=std::min(s.count,5))return false;
    s.scroll=s16(ram,g+1092);s.selected=s16(ram,g+1088);
    if(s.scroll<0 || s.scroll>std::max(0,s.count-5) || u32(ram,g+2144)!=unsigned(s.scroll) ||
       s.selected<s.scroll || s.selected>=std::min(s.count,s.scroll+5))return false;
    s.visible=std::min(5,s.count-s.scroll);s.selector_flags=u16(ram,g+1094);
    if(!(s.selector_flags&0x100) || s16(ram,g+2172)!=0 || ram[g+2185]!=1 ||
       ram[g+2212]!=128 || ram[g+2214]!=0 || s16(ram,g+2252)!=0 ||
       s16(ram,g+2260)!=0 || s16(ram,g+2262)!=0)return false;
    const unsigned x=u32(ram,g+2228),y=u32(ram,g+2232);
    if((x&15)||(y&15)||x<1728*16||x>(1728+640)*16||y<1824*16||y>(1824+448)*16)return false;
    s.layout={x,y};
    if(!fits(ram,0x429510+72*48,5*48))return false;
    for(int i=0;i<5;++i){const auto a=0x429510+(72+i)*48;
      if(s16(ram,a+12)!=11 || s16(ram,a+4)!=0 || s16(ram,a+6)!=24+54*i ||
         u32(ram,a)!=0x411570 || u32(ram,a+16)!=271 || u32(ram,a+20)!=44)return false;}
    std::copy_n(ram.begin()+g+2288,s.count*104,s.customization.begin());
    for(int i=0;i<s.count;++i){s.ids[i]=s16(ram,o+63376+2*i);s.flags[i]=ram[g+58+i];
      if(s.ids[i]<0 || s.ids[i]>=566 || (s.flags[i]&~3))return false;}
    return true;
}
bool same_state(const Snapshot &a,const Snapshot &b) {
    return a.binding==b.binding && a.count==b.count && a.scroll==b.scroll &&
        a.visible==b.visible && a.selector_flags==b.selector_flags && a.ids==b.ids &&
        a.flags==b.flags && a.layout==b.layout &&
        a.customization==b.customization;
}
bool same_rows(const Snapshot &a,const Snapshot &b) {
    for (int i=0;i<a.visible;++i) {
        const auto &x=a.rows[i],&y=b.rows[i];
        if (x.ordinal!=y.ordinal || x.item_id!=y.item_id || x.rect.left!=y.rect.left ||
            x.rect.top!=y.rect.top || x.rect.right!=y.rect.right || x.rect.bottom!=y.rect.bottom) return false;
    }
    return true;
}
} // namespace
bool same_surface(const Snapshot &a,const Snapshot &b) {
    return same_state(a,b) && same_rows(a,b) && same_view(a.viewport,b.viewport);
}
Bridge::Bridge(std::string_view sha):supported_(sha==retail_sha256) {}
void Bridge::cancel() { armed_row_=pending_row_=-1; drawing_=false; }
void Bridge::bind(Binding b) {if(live_!=b){cancel();live_=b;}}
bool Bridge::active(Ram ram) const {Snapshot s{};return supported_ && state(ram,live_,s);}
bool Bridge::begin_draw(Binding b,std::uint64_t frame,Viewport v) {
    drawing_=false;seen_.fill(false);draw_failed_=false;staged_={};
    if (!supported_ || b!=live_ || !b.active || !frame || !viewport(v)) return false;
    staged_.binding=b;staged_.frame=frame;staged_.viewport=v;drawing_=true;return true;
}
bool Bridge::row_draw(Ram ram,RowDraw d) {
 if(!drawing_ || draw_failed_)return false;
 auto fail=[&]{draw_failed_=true;return false;};Snapshot s{};
 if(d.pc!=0x11715c || !fits(ram,d.stack,2288) || !state(ram,live_,s))return fail();
 const auto g=live_.owner+2224;
 if(u32(ram,d.stack+2216)!=0x1163f4 || u32(ram,d.stack+2232)!=g ||
    u32(ram,d.stack+2256)!=0x1425fc)return fail();
 constexpr unsigned first=0x429510+72*48;
 if(d.sprite<first || (d.sprite-first)%48)return fail();
 const unsigned i=(d.sprite-first)/48;
 if(i>=unsigned(s.visible) || seen_[i] || s16(ram,d.sprite+12)!=11)return fail();
 // Type 11 uses params+272, not type 14's +416 and not Items type25.
 const auto p=d.stack+272;
 if(u32(ram,p)!=0x411570 || u32(ram,p+4)!=s.layout[0] ||
    u32(ram,p+8)!=s.layout[1]+(24+54*i)*16 || u32(ram,p+12)!=271*16 ||
    u32(ram,p+16)!=44*16 || s16(ram,d.sprite+8)!=0)return fail();
 if(std::any_of(seen_.begin(),seen_.end(),[](bool v){return v;})){
    if(!same_state(staged_,s))return fail();
 }else{s.frame=staged_.frame;s.viewport=staged_.viewport;staged_=s;}
 seen_[i]=true;return true;
}
bool Bridge::finish_draw(Ram ram,FinishDraw d,Snapshot&out) {
 out={};Snapshot s{};const bool was=drawing_;drawing_=false;
 if(!was||draw_failed_||d.pc!=0x142704||d.widget!=live_.owner+2224||
    !fits(ram,d.stack,116)||u32(ram,d.stack+64)!=0x14278c||
    u32(ram,d.stack+96)!=0x2e62e4 ||
    u32(ram,d.stack+112)!=(live_.phase==3?0x2dbc14u:0x2dbc58u)||
    !state(ram,live_,s)||!same_state(staged_,s)||!seen_[s.selected-s.scroll])return false;
 for(int i=0;i<s.visible;++i){
   const int x=int(s.layout[0]/16)-1728,y=int(s.layout[1]/16)-1824+24+54*i;
   if(x<0||y<0||x+271>640||y+44>448)return false;
   staged_.rows[i]={{x,y,x+271,y+44},s.scroll+i,s.ids[s.scroll+i]};
 }
 out=staged_;return true;
}
Action Bridge::handle(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    pending_row_=-1;
    auto refuse=[&] { cancel();return Action{}; };
    Snapshot now{};
    if (!supported_ || live!=live_ || p.binding!=live || !live.active || c.pc!=(live.phase==3?0x2dc1f0u:0x2dcc9cu) ||
        c.owner!=live.owner || c.return_pc!=0x13cd18 || std::uint64_t(c.stack)+48!=live.stack || !viewport(p.viewport) || e.frame!=p.frame ||
        e.viewport_revision!=p.viewport.revision || !std::isfinite(e.x) || !std::isfinite(e.y) ||
        !state(ram,live,now) || !same_state(p,now)) return refuse();
    if (e.kind==EventKind::cancel) return refuse();
    const double x=(e.x-p.viewport.left)*640/p.viewport.width;
    const double y=(e.y-p.viewport.top)*448/p.viewport.height;
    int row=-1;
    for (int i=0;i<p.visible;++i) {
        const auto &r=p.rows[i];
        if (x>=r.rect.left && x<r.rect.right && y>=r.rect.top && y<r.rect.bottom) {
            if (row!=-1) return refuse();row=i;
        }
    }
    if (row<0) return refuse();
    const auto &r=p.rows[row];
    if (r.ordinal!=p.scroll+row || r.item_id!=p.ids[r.ordinal] || !(p.flags[r.ordinal]&1)) return refuse();
    Action a{ActionKind::focus,r.ordinal,r.item_id,0x142f00,live.owner+2224};
    if (e.kind==EventKind::primary_up) {
        if (armed_row_!=row || !same_state(armed_,p) || !same_rows(armed_,p) ||
            !same_view(armed_.viewport,p.viewport) || !(p.flags[r.ordinal]&2) ||
            !(p.selector_flags&0x200)) return refuse();
        cancel();pending_=p;pending_row_=row;a.kind=ActionKind::confirm;return a;
    }
    if (e.kind==EventKind::primary_down) {
        if (armed_row_!=-1) return refuse();armed_=p;armed_row_=row;
    } else if (e.kind!=EventKind::move) return refuse();
    return a;
}
Action Bridge::scroll(Event e,int direction,const Snapshot &p,Binding live,Ram ram,Update c) {
    cancel();
    if(direction!=-1 && direction!=1) return {};
    e.kind=EventKind::move;
    if(handle(e,p,live,ram,c).kind!=ActionKind::focus) return {};
    Snapshot now{};
    if(!state(ram,live,now)) return {};
    const int ordinal=now.selected+direction;
    if(ordinal<0 || ordinal>=now.count || !(now.flags[ordinal]&1)) return {};
    return {ActionKind::focus,ordinal,now.ids[ordinal],0x142f00,live.owner+2224};
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
 const int row=pending_row_;pending_row_=-1;
 if(row<0 || original || live!=live_ || pending_.binding!=live || !live.active ||
    read.pc!=0x11e870 || read.selector!=live.owner+2282 || read.return_pc!=0x1422b0 ||
    !fits(ram,read.stack,80) || std::uint64_t(read.stack)+128!=live.stack ||
    u32(ram,read.stack+32)!=0x2e62c0 ||
    u32(ram,read.stack+48)!=(live.phase==3?0x2dc208u:0x2dccb4u) ||
    u32(ram,read.stack+72)!=0x13cd18)return original;
 Snapshot now{};const auto&r=pending_.rows[row];
 if(!state(ram,live,now)||!same_state(pending_,now)||now.selected!=r.ordinal||
    !(now.flags[r.ordinal]&2)||!(now.selector_flags&0x200))return original;
 return 0x2000;
}
} // namespace ps2::at1_shop_pointer
