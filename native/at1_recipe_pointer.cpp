#include "at1_recipe_pointer.hpp"

namespace ps2::at1_recipe_pointer {
using Ram = SourceRamView;
namespace list = ::at1::source_ui::item_list;
bool read_list(Ram ram, Binding b, LiveList &s, bool) {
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
    if (pc==0x312ec8) { cancel();live_={owner,++serial_,true};return true; }
    if (pc==0x313558) { if (result!=-1) { cancel();live_.active=false; } return true; }
    if (pc==0x317490) { reset();return true; }
    return false;
}
bool selector_ready(Ram ram,Binding live,Read read,const LiveList &now,bool cancelling,unsigned original) {
    return ram.range(read.stack,64) && ram.u32(read.stack+32)==0x31ade8 &&
        ram.u32(read.stack+48)==0x313424 &&
        (!cancelling || (!original && ram.range(read.stack,108) && ram.u32(read.stack+104)==0x13cd18)) &&
        ram.s16(live.owner+0x28000+28810)==now.records.id(now.selected);
}
} // namespace ps2::at1_recipe_pointer

