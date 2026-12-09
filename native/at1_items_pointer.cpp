#include "at1_items_pointer.hpp"

namespace ps2::at1_items_pointer {
using Ram = SourceRamView;
namespace list = ::at1::source_ui::item_list;
bool read_list(Ram ram, Binding b, LiveList &s, bool allow_empty) {
    if (!b.active || !b.generation || (b.owner&15) || !b.owner || !ram.range(b.owner,29472)) return false;
    // Main phase only: nested use/target dialogs own different navigation.
    if(ram.u16(b.owner)!=0 || ram.u16(b.owner+2)!=0 || ram.u32(b.owner+1032)!=1 ||
       ram.u32(b.owner+8)!=b.owner || ram.u32(b.owner+20)!=0x2c48ec ||
       ram.u32(b.owner+24)!=0x2c492c || ram.u32(b.owner+432)!=0x2c4aa4)return false;
    s.category=static_cast<std::int32_t>(ram.u32(b.owner+29432));
    if(s.category<0 || s.category>7 || ram.s16(b.owner+2556)!=s.category)return false;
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
bool same_surface(const Snapshot &a,const Snapshot &b) {
    return same_header(a,b) && at1_pointer::same_list_surface(a,b);
}
bool Bridge::active(Ram ram) const {LiveList s{};return read_list(ram,live_,s) && s.records.valid();}
bool Bridge::empty_active(Ram ram) const {LiveList s{};return read_list(ram,live_,s,true)&&s.count==0;}
bool Bridge::empty_snapshot(Ram ram,std::uint64_t frame,Viewport v,Snapshot&out) const {
    out={};LiveList s{};
    if(!supported_||!frame||!::at1::ui_coordinates::source::valid(v)||!read_list(ram,live_,s,true)||s.count!=0)return false;
    static_cast<ListState &>(out)=s;
    out.frame=frame;out.viewport=v;return true;
}
bool Bridge::lifetime(unsigned pc,unsigned owner,int) {
    if(!supported_)return false;
    if(pc==0x2c54a4) {
        reset();if(!owner || (owner&15) || owner>0x2000000-29472)return false;
        live_={owner,++serial_,true};return true;
    }
    if(pc==0x2c54bc && live_.owner==owner){reset();return true;}
    return false;
}
bool Bridge::cancel_input(Event e,const Snapshot&p,Binding live,Ram ram,Update c) {
    cancel();LiveList now{};
    if(!supported_||live!=live_||p.binding!=live||!live.active||c.pc!=0x2c4ca8||c.owner!=live.owner||
       !::at1::ui_coordinates::source::valid(p.viewport)||e.frame!=p.frame||e.viewport_revision!=p.viewport.revision||
       !read_list(ram,live,now,p.count==0)||!matches(p,now)||now.selected!=p.selected||!(now.selector_flags&0x400))return false;
    pending_=p;pending_row_=-2;return true;
}
std::uint32_t Bridge::pressed_read(Ram ram,Binding live,Read read,std::uint32_t original) {
    const int row=pending_row_;pending_row_=-1;
    if (row==-1 || live!=live_ || pending_.binding!=live || !live.active || read.pc!=(row==-2?0x11e900u:0x11e870u) ||
        read.selector!=live.owner+2762 || read.return_pc!=0x1422b0 || !ram.range(read.stack,76) ||
        read.stack+128!=live.owner || ram.u32(read.stack+32)!=0x31ade8 || ram.u32(read.stack+48)!=0x2c490c ||
        ram.u32(read.stack+72)!=0x13ccf8) return original;
    LiveList now{};
    if(row==-2){
        if(!read_list(ram,live,now,pending_.count==0)||!matches(pending_,now)||now.selected!=pending_.selected||!(now.selector_flags&0x400))return original;
        return original|0x4000;
    }
    if(row<0||row>=10)return original;
    const auto &r=pending_.rows[row];
    if (!read_list(ram,live,now) || !matches(pending_,now) || now.selected!=r.ordinal ||
        static_cast<std::int32_t>(ram.u32(live.owner+29436))!=r.id || !(now.records.flags[r.ordinal]&2) ||
        !(now.selector_flags&0x200)) return original;
    return original|0x2000;
}
} // namespace ps2::at1_items_pointer
