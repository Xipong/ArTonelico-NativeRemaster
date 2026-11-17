#include "at1_items_pointer.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_items_pointer {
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
bool state(Ram ram, Binding b, Snapshot &s, bool allow_empty=false) {
    if (!b.active || !b.generation || (b.owner&15) || !b.owner || !fits(ram,b.owner,29472)) return false;
    // Main phase only: nested use/target dialogs own different navigation.
    if(u16(ram,b.owner)!=0 || u16(ram,b.owner+2)!=0 || u32(ram,b.owner+1032)!=1 ||
       u32(ram,b.owner+8)!=b.owner || u32(ram,b.owner+20)!=0x2c48ec ||
       u32(ram,b.owner+24)!=0x2c492c || u32(ram,b.owner+432)!=0x2c4aa4)return false;
    s.category=static_cast<std::int32_t>(u32(ram,b.owner+29432));
    if(s.category<0 || s.category>7 || s16(ram,b.owner+2556)!=s.category)return false;
    const auto l=b.owner+2688, g=l+16;
    s.binding=b;s.mode=s16(ram,l+4);s.count=s16(ram,l+21550);
    if ((s.mode!=3 && s.mode!=4) || s.count<0 || (!allow_empty && s.count==0) || s.count>566) return false;
    const unsigned t=s.mode==3?0x4207b0:0x41f070;
    const unsigned stride=s.mode==3?4:5, hi=s.mode==3?46:56;
    if (!fits(ram,t,(hi+10)*48) || u32(ram,g)!=t || u32(ram,g+12)!=10 ||
        u32(ram,g+16)!=4 || u32(ram,g+20)!=stride || u32(ram,g+24)!=unsigned(s.count) ||
        u32(ram,g+28)!=unsigned(s16(ram,l+6)) || u32(ram,g+28)<1 ||
        u32(ram,g+28)>unsigned((20416-2304)/(std::max(s.count,1)*8)) || u32(ram,g+32)!=unsigned(s.mode) ||
        u32(ram,g+36)!=l+2304 || u32(ram,g+40)!=6 || u32(ram,g+44)!=hi ||
        s16(ram,g+1082)!=s.count || s16(ram,g+1084)!=1 || s16(ram,g+1086)!=0 ||
        s16(ram,g+1090)!=std::min(s.count,10)) return false;
    s.scroll=s16(ram,g+1092);s.selected=s16(ram,g+1088);
    if (s.scroll<0 || s.scroll>std::max(0,s.count-10) || u32(ram,g+2144)!=unsigned(s.scroll) ||
        (s.count==0 ? (s.selected!=0 || s.scroll!=0) : (s.selected<s.scroll || s.selected>=std::min(s.count,s.scroll+10)))) return false;
    s.visible=std::min(10,s.count-s.scroll);
    s.selector_flags=u16(ram,g+1094);
    // Settled, fully opaque native list only. No interpolation or guessed clipping.
    if (!(s.selector_flags&0x100) || s16(ram,g+2172)!=0 || ram[g+2185]!=1 ||
        ram[g+2212]!=128 || ram[g+2214]!=0 || s16(ram,g+2252)!=0 ||
        s16(ram,g+2260)!=0 || s16(ram,g+2262)!=0) return false;
    const unsigned x=u32(ram,g+2228), y=u32(ram,g+2232);
    if ((x&15) || (y&15) || x<1728*16 || x>(1728+640)*16 ||
        y<1824*16 || y>(1824+448)*16) return false;
    s.layout={t,x,y,unsigned(u16(ram,l)),unsigned(u16(ram,l+2)),unsigned(u16(ram,l+6)),hi};
    for (int i=0;i<s.visible;++i) {
        const auto a=t+(hi+i)*48, atlas=u32(ram,a);
        if (s16(ram,a+12)!=25 || s16(ram,a+4)!=-7 || s16(ram,a+6)!=18+24*i ||
            u32(ram,a+16)!=273 || u32(ram,a+20)!=20 ||
            (atlas!=0x411480 && atlas!=0x4114d0 && atlas!=0x411520) || !fits(ram,atlas,60) ||
            s16(ram,atlas+12)!=20 || s16(ram,atlas+16)!=0 || s16(ram,atlas+18)!=0) return false;
    }
    if(s.count==0 && !std::all_of(ram.begin()+g+58,ram.begin()+g+58+1024,[](auto v){return v==0;}))return false;
    std::copy_n(ram.begin()+l+2304, s.count*8*u32(ram,g+28), s.customization.begin());
    for (int i=0;i<s.count;++i) {
        s.ids[i]=s16(ram,l+20416+2*i);s.eligibility[i]=s16(ram,l+21552+2*i);s.flags[i]=ram[g+58+i];
        // Empty/sentinel rows never become consumable Items targets.
        if (s.ids[i]<0 || s.ids[i]>=566 || s.flags[i]!=(s.eligibility[i]?3:1)) return false;
    }
    return true;
}
bool same_state(const Snapshot &a,const Snapshot &b) {
    return a.binding==b.binding && a.mode==b.mode && a.category==b.category && a.count==b.count && a.scroll==b.scroll &&
        a.visible==b.visible && a.selector_flags==b.selector_flags && a.ids==b.ids &&
        a.eligibility==b.eligibility && a.flags==b.flags && a.layout==b.layout &&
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
void Bridge::reset() { cancel();allocation_=0;live_={};drawing_=false; }
bool Bridge::active(Ram ram) const {Snapshot s{};return state(ram,live_,s);}
bool Bridge::empty_active(Ram ram) const {Snapshot s{};return state(ram,live_,s,true)&&s.count==0;}
bool Bridge::empty_snapshot(Ram ram,std::uint64_t frame,Viewport v,Snapshot&out) const {
    out={};if(!supported_||!frame||!viewport(v)||!state(ram,live_,out,true)||out.count!=0)return false;
    out.frame=frame;out.viewport=v;return true;
}
bool Bridge::lifetime(unsigned pc,unsigned owner,int) {
    if(!supported_)return false;
    if(pc==0x2c54a4) {
        reset();if(!owner || (owner&15) || owner>0x2000000-29472)return false;
        allocation_=owner;live_={owner,++serial_,true};return true;
    }
    if(pc==0x2c54bc && allocation_==owner){reset();return true;}
    return false;
}
bool Bridge::begin_draw(Binding b,std::uint64_t frame,Viewport v) {
    drawing_=false;seen_.fill(false);draw_failed_=false;staged_={};
    if (!supported_ || b!=live_ || !b.active || !frame || !viewport(v)) return false;
    staged_.binding=b;staged_.frame=frame;staged_.viewport=v;drawing_=true;return true;
}
bool Bridge::row_draw(Ram ram,RowDraw d) {
    if (!drawing_ || draw_failed_) return false;
    auto fail=[&] { draw_failed_=true;return false; };
    Snapshot s{};
    if (d.pc!=0x117e68 || !fits(ram,d.stack,2288) || !state(ram,live_,s)) return fail();
    const auto g=live_.owner+2704;
    if (u32(ram,d.stack+2216)!=0x1163f4 || u32(ram,d.stack+2232)!=g ||
        u32(ram,d.stack+2256)!=0x1425fc) return fail();
    const unsigned t=s.layout[0], hi=s.layout[6];
    if (d.sprite<t+hi*48 || (d.sprite-t-hi*48)%48) return fail();
    const unsigned i=(d.sprite-t-hi*48)/48;
    if (i>=unsigned(s.visible) || seen_[i] || !fits(ram,d.sprite,48)) return fail();
    const auto primitive=d.stack+1696;
    const unsigned atlas=u32(ram,d.sprite);
    if ((atlas!=0x411480 && atlas!=0x4114d0 && atlas!=0x411520) || !fits(ram,atlas,60) ||
        s16(ram,d.sprite+12)!=25 || s16(ram,d.sprite+8)!=0 || s16(ram,d.sprite+4)!=-7 ||
        s16(ram,d.sprite+6)!=18+24*int(i) || u32(ram,d.sprite+16)!=273 ||
        u32(ram,d.sprite+20)!=20 || s16(ram,atlas+16)!=0 || s16(ram,atlas+18)!=0 ||
        s16(ram,atlas+12)!=20 || u32(ram,primitive+24)!=atlas ||
        u32(ram,primitive+8)!=273*16 || (u32(ram,primitive+28)&7)!=5 ||
        s16(ram,primitive+20)!=0) return fail();
    const int x=static_cast<std::int32_t>(u32(ram,primitive));
    const int y=static_cast<std::int32_t>(u32(ram,primitive+4));
    if (x!=int(s.layout[1])-7*16 || y!=int(s.layout[2])+(18+24*int(i))*16) return fail();
    const int left=x/16-1728, top=y/16-1824;
    if (left<0 || top<0 || left+273>640 || top+20>448) return fail();
    if (std::any_of(seen_.begin(),seen_.end(),[](bool v){return v;})) {
        if (!same_state(staged_,s)) return fail();
    } else {
        s.frame=staged_.frame;s.viewport=staged_.viewport;staged_=s;
    }
    staged_.rows[i]={{left,top,left+273,top+20},s.scroll+int(i),s.ids[s.scroll+i]};
    seen_[i]=true;return true;
}
bool Bridge::finish_draw(Ram ram,FinishDraw d,Snapshot &out) {
    out={};Snapshot s{};const bool was=drawing_;drawing_=false;
    if (!was || draw_failed_ || d.pc!=0x142704 || d.widget!=live_.owner+2704 ||
        !fits(ram,d.stack,116) || u32(ram,d.stack+64)!=0x14278c ||
        u32(ram,d.stack+96)!=0x31ae04 || u32(ram,d.stack+112)!=0x2c497c ||
        !state(ram,live_,s) || !same_state(staged_,s)) return false;
    // Native renders only the current highlight. The SAME native frame records
    // exist for every visible cell; derive their rectangles from those records
    // and the actually rendered reference origin, not from a screenshot/grid.
    if (!seen_[s.selected-s.scroll]) return false;
    for (int i=0;i<s.visible;++i) {
        const unsigned a=s.layout[0]+(s.layout[6]+i)*48;
        if (s16(ram,a+12)!=25 || s16(ram,a+4)!=-7 || s16(ram,a+6)!=18+24*i ||
            u32(ram,a+16)!=273 || u32(ram,a+20)!=20) return false;
        const int x=int(s.layout[1]/16)-1728+s16(ram,a+4);
        const int y=int(s.layout[2]/16)-1824+s16(ram,a+6);
        if (x<0 || y<0 || x+273>640 || y+20>448) return false;
        staged_.rows[i]={{x,y,x+273,y+20},s.scroll+i,s.ids[s.scroll+i]};
    }
    out=staged_;return true;
}
Action Bridge::handle(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    pending_row_=-1;
    auto refuse=[&] { cancel();return Action{}; };
    Snapshot now{};
    if (!supported_ || live!=live_ || p.binding!=live || !live.active || c.pc!=0x2c4ca8 ||
        c.owner!=live.owner || !viewport(p.viewport) || e.frame!=p.frame ||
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
    Action a{ActionKind::focus,r.ordinal,r.item_id,0x142f00,live.owner+2704};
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
    return {ActionKind::focus,ordinal,now.ids[ordinal],0x142f00,live.owner+2704};
}
bool Bridge::cancel_input(Event e,const Snapshot&p,Binding live,Ram ram,Update c) {
    cancel();Snapshot now{};
    if(!supported_||live!=live_||p.binding!=live||!live.active||c.pc!=0x2c4ca8||c.owner!=live.owner||
       !viewport(p.viewport)||e.frame!=p.frame||e.viewport_revision!=p.viewport.revision||
       !state(ram,live,now,p.count==0)||!same_state(p,now)||now.selected!=p.selected||!(now.selector_flags&0x400))return false;
    pending_=p;pending_row_=-2;return true;
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
    const int row=pending_row_;pending_row_=-1;
    if (row==-1 || live!=live_ || pending_.binding!=live || !live.active || read.pc!=(row==-2?0x11e900u:0x11e870u) ||
        read.selector!=live.owner+2762 || read.return_pc!=0x1422b0 || !fits(ram,read.stack,76) ||
        read.stack+128!=live.owner || u32(ram,read.stack+32)!=0x31ade8 || u32(ram,read.stack+48)!=0x2c490c ||
        u32(ram,read.stack+72)!=0x13ccf8) return original;
    Snapshot now{};
    if(row==-2){
        if(!state(ram,live,now,pending_.count==0)||!same_state(pending_,now)||now.selected!=pending_.selected||!(now.selector_flags&0x400))return original;
        return original|0x4000;
    }
    if(row<0||row>=10)return original;
    const auto &r=pending_.rows[row];
    if (!state(ram,live,now) || !same_state(pending_,now) || now.selected!=r.ordinal ||
        static_cast<std::int32_t>(u32(ram,live.owner+29436))!=r.item_id || !(now.flags[r.ordinal]&2) ||
        !(now.selector_flags&0x200)) return original;
    return original|0x2000;
}
} // namespace ps2::at1_items_pointer
