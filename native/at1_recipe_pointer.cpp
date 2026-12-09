#include "at1_recipe_pointer.hpp"
#include "at1_source_item_list.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_recipe_pointer {
namespace {
using Ram = SourceRamView;
namespace list = ::at1::source_ui::item_list;
bool fits(Ram r, std::uint32_t p, std::uint32_t n) { return p <= r.size() && n <= r.size()-p; }
unsigned u16(Ram r, unsigned p) { return r[p] | (unsigned(r[p+1])<<8); }
int s16(Ram r, unsigned p) { return static_cast<std::int16_t>(u16(r,p)); }
unsigned u32(Ram r, unsigned p) { return u16(r,p) | (u16(r,p+2)<<16); }
bool viewport(Viewport v) { return ::at1::ui_coordinates::source::valid(v); }
struct LiveList : ListState {
    ::at1::source_ui::ListRecordView records;
};
bool state(Ram ram, Binding b, LiveList &s) {
    if (!b.active || !b.generation || (b.owner&15) || !b.owner || !fits(ram,b.owner,0x2f630)) return false;
    s.binding=b;
    return list::read(ram,b.owner+2400,s);
}
bool same_header(const ListState &a,const ListState &b) {
    return a.binding==b.binding && list::same_state(a,b);
}
bool matches(const Snapshot &snapshot, const LiveList &live) {
    return same_header(snapshot, live) && snapshot.records.matches(live.records);
}
} // namespace
bool same_surface(const Snapshot &a,const Snapshot &b) {
    return same_header(a,b) && at1_pointer::same_list_surface(a,b);
}

void Bridge::reset() { cancel();staged_.records={};allocation_=0;live_={}; }
bool Bridge::lifetime(unsigned pc,unsigned owner,int result) {
    if (!supported_) return false;
    if (pc==0x317488) {
        reset();if (!owner || (owner&15) || owner>0x2000000-0x2f630) return false;
        allocation_=owner;live_={owner,++serial_,false};return true;
    }
    if (!allocation_ || owner!=allocation_) return false;
    if (pc==0x312ec8) { cancel();drawing_=false;live_={owner,++serial_,true};return true; }
    if (pc==0x313558) { if (result!=-1) { cancel();drawing_=false;live_.active=false; } return true; }
    if (pc==0x317490) { reset();return true; }
    return false;
}
bool Bridge::row_draw(Ram ram, RowDraw draw) {
    if (!drawing_ || draw_failed_) return false;
    LiveList current{};
    unsigned index{};
    draw_failed_ = !state(ram, live_, current) ||
        !list::rendered_row(ram, current, live_.owner + 2416, draw.pc, draw.stack, draw.sprite, index) ||
        !observe_row(index, current, same_header);
    return !draw_failed_;
}
bool Bridge::finish_draw(Ram ram, FinishDraw draw, Snapshot &out) {
    out = {};
    LiveList current{};
    if (!finish_call(ram, draw, live_.owner + 2416, 0x31ae04, 0x312cb8) ||
        !state(ram, live_, current) || !matches(staged_, current)) return false;
    return finish_rows(current, [&](int row, Rect &rect) {
        return list::rectangle(ram, current, row, rect);
    }, out);
}
Action Bridge::handle(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    LiveList now{};
    if (!current_event(e, p, live) || c.pc != 0x3132e8 || c.owner != live.owner ||
        !std::isfinite(e.x) || !std::isfinite(e.y) || !state(ram, live, now) || !matches(p, now)) return refuse();
    return handle_row(e, p, now.records, live.owner + 2416);
}
Action Bridge::scroll(Event e,int direction,const Snapshot &p,Binding live,Ram ram,Update c,int from) {
    cancel();
    LiveList now{};
    if ((direction != -1 && direction != 1) || !p.frame || !current_event(e, p, live) ||
        c.pc != 0x3132e8 || c.owner != live.owner || !state(ram, live, now) || !matches(p, now)) return {};
    return scroll_row(e, direction, p, now, from, live.owner + 2416);
}
bool Bridge::cancel_input(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    cancel();LiveList now{};
    if(!supported_ || e.kind!=EventKind::cancel || live!=live_ || p.binding!=live || !live.active ||
       c.pc!=0x3132e8 || c.owner!=live.owner || !p.frame || e.frame!=p.frame ||
       !viewport(p.viewport) || e.viewport_revision!=p.viewport.revision ||
       !state(ram,live,now) || !matches(p,now) || now.selected!=p.selected || !(now.selector_flags&0x400))return false;
    pending_=p;pending_row_=-2;return true;
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
    const int row=pending_row_;pending_row_=-1;
    const bool cancelling=row==-2;
    if ((row<0&&!cancelling) || live!=live_ || pending_.binding!=live || !live.active ||
        read.pc!=(cancelling?0x11e900u:0x11e870u) ||
        read.selector!=live.owner+2474 || read.return_pc!=0x1422b0 || !fits(ram,read.stack,64) ||
        u32(ram,read.stack+32)!=0x31ade8 || u32(ram,read.stack+48)!=0x313424) return original;
    LiveList now{};
    if(cancelling) {
        if(original || !fits(ram,read.stack,108) || u32(ram,read.stack+104)!=0x13cd18 ||
           !state(ram,live,now) || !matches(pending_,now) || now.selected!=pending_.selected ||
           s16(ram,live.owner+0x28000+28810)!=now.records.id(pending_.selected) || !(now.selector_flags&0x400))return original;
        return 0x4000;
    }
    const auto &r=pending_.rows[row];
    if (!state(ram,live,now) || !matches(pending_,now) || now.selected!=r.ordinal ||
        s16(ram,live.owner+0x28000+28810)!=r.id || !(now.records.flags[r.ordinal]&2) ||
        !(now.selector_flags&0x200)) return original;
    return original|0x2000;
}
} // namespace ps2::at1_recipe_pointer

