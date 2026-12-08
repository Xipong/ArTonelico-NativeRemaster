#include "at1_items_pointer.hpp"
#include "at1_source_item_list.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_items_pointer {
namespace {
using Ram = std::span<const std::uint8_t>;
namespace list = ::at1::source_ui::item_list;
bool fits(Ram r, std::uint32_t p, std::uint32_t n) { return p <= r.size() && n <= r.size()-p; }
unsigned u16(Ram r, unsigned p) { return r[p] | (unsigned(r[p+1])<<8); }
int s16(Ram r, unsigned p) { return static_cast<std::int16_t>(u16(r,p)); }
unsigned u32(Ram r, unsigned p) { return u16(r,p) | (u16(r,p+2)<<16); }
bool viewport(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
bool same_view(Viewport a, Viewport b) {
    return a.revision==b.revision && a.left==b.left && a.top==b.top && a.width==b.width && a.height==b.height;
}
struct LiveList : ListState {
    ::at1::source_ui::ListRecordView records;
};
bool state(Ram ram, Binding b, LiveList &s, bool allow_empty=false) {
    if (!b.active || !b.generation || (b.owner&15) || !b.owner || !fits(ram,b.owner,29472)) return false;
    // Main phase only: nested use/target dialogs own different navigation.
    if(u16(ram,b.owner)!=0 || u16(ram,b.owner+2)!=0 || u32(ram,b.owner+1032)!=1 ||
       u32(ram,b.owner+8)!=b.owner || u32(ram,b.owner+20)!=0x2c48ec ||
       u32(ram,b.owner+24)!=0x2c492c || u32(ram,b.owner+432)!=0x2c4aa4)return false;
    s.category=static_cast<std::int32_t>(u32(ram,b.owner+29432));
    if(s.category<0 || s.category>7 || s16(ram,b.owner+2556)!=s.category)return false;
    s.binding=b;
    if (!list::read(ram,b.owner+2688,s,allow_empty)) return false;
    // 31BE34 gives an empty category one display-only entry with ID -1.
    // Expose the same cancel-only state as a zero-row list to the pointer.
    if (s.count==1 && s.records.id(0)==0xffff && s.records.flags[0]==1 &&
        !s.records.eligibility[0] && !s.records.eligibility[1]) {
        if (!allow_empty) return false;
        s.count=0;
        s.visible=0;
        s.records={};
    }
    return true;
}
bool same_header(const ListState &a,const ListState &b) {
    return a.binding==b.binding && a.category==b.category && list::same_state(a,b);
}
bool matches(const Snapshot &snapshot, const LiveList &live) {
    return same_header(snapshot, live) && snapshot.records.matches(live.records);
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
    return same_header(a,b) && a.records==b.records && same_rows(a,b) && same_view(a.viewport,b.viewport);
}
Bridge::Bridge(std::string_view sha):supported_(sha==retail_sha256) {}
void Bridge::cancel_actions() {
    armed_row_=pending_row_=-1;
    armed_.records={};
    pending_.records={};
}
void Bridge::cancel() { cancel_actions(); drawing_=false; }
void Bridge::reset() { cancel();staged_.records={};allocation_=0;live_={}; }
bool Bridge::active(Ram ram) const {LiveList s{};return state(ram,live_,s) && s.records.valid();}
bool Bridge::empty_active(Ram ram) const {LiveList s{};return state(ram,live_,s,true)&&s.count==0;}
bool Bridge::empty_snapshot(Ram ram,std::uint64_t frame,Viewport v,Snapshot&out) const {
    out={};LiveList s{};
    if(!supported_||!frame||!viewport(v)||!state(ram,live_,s,true)||s.count!=0)return false;
    static_cast<ListState &>(out)=s;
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
    drawing_=false;seen_.fill(false);draw_failed_=false;staged_.rows={};
    if (!supported_ || b!=live_ || !b.active || !frame || !viewport(v)) return false;
    staged_.binding=b;staged_.frame=frame;staged_.viewport=v;drawing_=true;return true;
}
bool Bridge::row_draw(Ram ram,RowDraw d) {
    if (!drawing_ || draw_failed_) return false;
    auto fail=[&] { draw_failed_=true;return false; };
    LiveList s{};
    unsigned i=0; Rect rect{};
    if (!state(ram,live_,s) ||
        !list::rendered_row(ram,s,live_.owner+2704,d.pc,d.stack,d.sprite,i,rect) || seen_[i]) return fail();
    if (std::any_of(seen_.begin(),seen_.end(),[](bool v){return v;})) {
        if (!matches(staged_,s)) return fail();
    } else {
        if (!staged_.records.retain(s.records)) return fail();
        static_cast<ListState &>(staged_) = s;
    }
    staged_.rows[i]={rect,s.scroll+int(i),s.records.id(s.scroll+i)};
    seen_[i]=true;return true;
}
bool Bridge::finish_draw(Ram ram,FinishDraw d,Snapshot &out) {
    out={};LiveList s{};const bool was=drawing_;drawing_=false;
    if (!was || draw_failed_ || d.pc!=0x142704 || d.widget!=live_.owner+2704 ||
        !fits(ram,d.stack,116) || u32(ram,d.stack+64)!=0x14278c ||
        u32(ram,d.stack+96)!=0x31ae04 || u32(ram,d.stack+112)!=0x2c497c ||
        !state(ram,live_,s) || !matches(staged_,s)) return false;
    // Native renders only the current highlight. The SAME native frame records
    // exist for every visible cell; derive their rectangles from those records
    // and the actually rendered reference origin, not from a screenshot/grid.
    if (!seen_[s.selected-s.scroll]) return false;
    for (int i=0;i<s.visible;++i) {
        Rect rect{};
        if (!list::rectangle(ram,s,i,rect)) return false;
        staged_.rows[i]={rect,s.scroll+i,s.records.id(s.scroll+i)};
    }
    out=staged_;return true;
}
Action Bridge::handle(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    pending_row_=-1;
    auto refuse=[&] { cancel();return Action{}; };
    LiveList now{};
    if (!supported_ || live!=live_ || p.binding!=live || !live.active || c.pc!=0x2c4ca8 ||
        c.owner!=live.owner || !viewport(p.viewport) || e.frame!=p.frame ||
        e.viewport_revision!=p.viewport.revision || !std::isfinite(e.x) || !std::isfinite(e.y) ||
        !state(ram,live,now) || !matches(p,now)) return refuse();
    if (e.kind==EventKind::cancel) return refuse();
    const auto point = ::at1::ui_coordinates::source::to_logical(p.viewport, {e.x,e.y});
    const auto x=point.x, y=point.y;
    int row=-1;
    for (int i=0;i<p.visible;++i) {
        const auto &r=p.rows[i];
        if (x>=r.rect.left && x<r.rect.right && y>=r.rect.top && y<r.rect.bottom) {
            if (row!=-1) return refuse();row=i;
        }
    }
    if (row<0) return refuse();
    const auto &r=p.rows[row];
    if (r.ordinal!=p.scroll+row || r.item_id!=now.records.id(r.ordinal) || !(now.records.flags[r.ordinal]&1)) return refuse();
    Action a{ActionKind::focus,r.ordinal,r.item_id,0x142f00,live.owner+2704};
    if (e.kind==EventKind::primary_up) {
        if (armed_row_!=row || !same_surface(armed_,p) || !(now.records.flags[r.ordinal]&2) ||
            !(p.selector_flags&0x200)) return refuse();
        cancel();pending_=p;pending_row_=row;a.kind=ActionKind::confirm;return a;
    }
    if (e.kind==EventKind::primary_down) {
        if (armed_row_!=-1) return refuse();armed_=p;armed_row_=row;
    } else if (e.kind!=EventKind::move) return refuse();
    return a;
}
Action Bridge::scroll(Event e,int direction,const Snapshot &p,Binding live,Ram ram,Update c,int from) {
    cancel();
    LiveList now{};
    if((direction!=-1 && direction!=1) || !supported_ || live!=live_ || p.binding!=live || !live.active ||
       c.pc!=0x2c4ca8 || c.owner!=live.owner ||
       !viewport(p.viewport) || !p.frame || e.frame!=p.frame || e.viewport_revision!=p.viewport.revision ||
       !state(ram,live,now) || !matches(p,now) || !at1_pointer::list_scroll_hit(p,e))return {};
    const int selected=from<0 ? now.selected : from;
    if(selected<0 || selected>=now.count)return {};
    const int ordinal=selected+direction;
    if(ordinal<0 || ordinal>=now.count || !(now.records.flags[ordinal]&1))return {};
    return {ActionKind::focus,ordinal,now.records.id(ordinal),0x142f00,live.owner+2704};
}
bool Bridge::cancel_input(Event e,const Snapshot&p,Binding live,Ram ram,Update c) {
    cancel();LiveList now{};
    if(!supported_||live!=live_||p.binding!=live||!live.active||c.pc!=0x2c4ca8||c.owner!=live.owner||
       !viewport(p.viewport)||e.frame!=p.frame||e.viewport_revision!=p.viewport.revision||
       !state(ram,live,now,p.count==0)||!matches(p,now)||now.selected!=p.selected||!(now.selector_flags&0x400))return false;
    pending_=p;pending_row_=-2;return true;
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
    const int row=pending_row_;pending_row_=-1;
    if (row==-1 || live!=live_ || pending_.binding!=live || !live.active || read.pc!=(row==-2?0x11e900u:0x11e870u) ||
        read.selector!=live.owner+2762 || read.return_pc!=0x1422b0 || !fits(ram,read.stack,76) ||
        read.stack+128!=live.owner || u32(ram,read.stack+32)!=0x31ade8 || u32(ram,read.stack+48)!=0x2c490c ||
        u32(ram,read.stack+72)!=0x13ccf8) return original;
    LiveList now{};
    if(row==-2){
        if(!state(ram,live,now,pending_.count==0)||!matches(pending_,now)||now.selected!=pending_.selected||!(now.selector_flags&0x400))return original;
        return original|0x4000;
    }
    if(row<0||row>=10)return original;
    const auto &r=pending_.rows[row];
    if (!state(ram,live,now) || !matches(pending_,now) || now.selected!=r.ordinal ||
        static_cast<std::int32_t>(u32(ram,live.owner+29436))!=r.item_id || !(now.records.flags[r.ordinal]&2) ||
        !(now.selector_flags&0x200)) return original;
    return original|0x2000;
}
} // namespace ps2::at1_items_pointer
