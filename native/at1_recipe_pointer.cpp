#include "at1_recipe_pointer.hpp"

namespace ps2::at1_recipe_pointer {
using Ram = SourceRamView;
namespace list = ::at1::source_ui::item_list;
bool read_list(Ram ram, Binding b, LiveList &s) {
    if (!b.active || !b.generation || (b.owner&15) || !b.owner || !ram.range(b.owner,0x2f630)) return false;
    s.binding=b;
    return list::read(ram,b.owner+2400,s);
}
bool same_header(const ListState &a,const ListState &b) {
    return a.binding==b.binding && list::same_state(a,b);
}
bool same_surface(const Snapshot &a,const Snapshot &b) {
    return same_header(a,b) && at1_pointer::same_list_surface(a,b);
}
bool Bridge::lifetime(unsigned pc,unsigned owner,int result) {
    if (!supported_) return false;
    if (pc==0x317488) {
        reset();if (!owner || (owner&15) || owner>0x2000000-0x2f630) return false;
        live_={owner,++serial_,false};return true;
    }
    if (!live_.owner || owner!=live_.owner) return false;
    if (pc==0x312ec8) { cancel();drawing_=false;live_={owner,++serial_,true};return true; }
    if (pc==0x313558) { if (result!=-1) { cancel();drawing_=false;live_.active=false; } return true; }
    if (pc==0x317490) { reset();return true; }
    return false;
}
bool Bridge::cancel_input(Event e,const Snapshot &p,Binding live,Ram ram,Update c) {
    cancel();LiveList now{};
    if(!supported_ || e.kind!=EventKind::cancel || live!=live_ || p.binding!=live || !live.active ||
       c.pc!=0x3132e8 || c.owner!=live.owner || !p.frame || e.frame!=p.frame ||
       !::at1::ui_coordinates::source::valid(p.viewport) || e.viewport_revision!=p.viewport.revision ||
       !read_list(ram,live,now) || !matches(p,now) || now.selected!=p.selected || !(now.selector_flags&0x400))return false;
    pending_=p;pending_row_=-2;return true;
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
    const int row=pending_row_;pending_row_=-1;
    const bool cancelling=row==-2;
    if ((row<0&&!cancelling) || live!=live_ || pending_.binding!=live || !live.active ||
        read.pc!=(cancelling?0x11e900u:0x11e870u) ||
        read.selector!=live.owner+2474 || read.return_pc!=0x1422b0 || !ram.range(read.stack,64) ||
        ram.u32(read.stack+32)!=0x31ade8 || ram.u32(read.stack+48)!=0x313424) return original;
    LiveList now{};
    if(cancelling) {
        if(original || !ram.range(read.stack,108) || ram.u32(read.stack+104)!=0x13cd18 ||
           !read_list(ram,live,now) || !matches(pending_,now) || now.selected!=pending_.selected ||
           ram.s16(live.owner+0x28000+28810)!=now.records.id(pending_.selected) || !(now.selector_flags&0x400))return original;
        return 0x4000;
    }
    const auto &r=pending_.rows[row];
    if (!read_list(ram,live,now) || !matches(pending_,now) || now.selected!=r.ordinal ||
        ram.s16(live.owner+0x28000+28810)!=r.id || !(now.records.flags[r.ordinal]&2) ||
        !(now.selector_flags&0x200)) return original;
    return original|0x2000;
}
} // namespace ps2::at1_recipe_pointer

