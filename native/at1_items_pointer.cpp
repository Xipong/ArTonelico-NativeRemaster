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
bool Bridge::active(Ram ram) const {LiveList s{};return read_list(ram,live_,s) && s.records.valid();}
bool Bridge::empty_active(Ram ram) const {LiveList s{};return read_list(ram,live_,s,true)&&s.count==0;}
bool Bridge::empty_snapshot(Ram ram,std::uint64_t frame,Viewport v,Snapshot&out) const {
    out={};LiveList s{};
    if(!supported_||!frame||!::at1::ui_coordinates::source::valid(v)||!read_list(ram,live_,s,true)||s.count!=0)return false;
    static_cast<at1_pointer::ListState<Binding> &>(out)=s;
    out.frame=frame;out.viewport=v;return true;
}
bool checkpoint_list(Ram ram,Binding binding) {
    LiveList list{};
    return lifetime_site(ram,0x2c54a4) && lifetime_site(ram,0x2c54bc) &&
        read_list(ram,binding,list,true) && (!list.count || list.records.valid());
}
bool Bridge::restore_checkpoint(Ram ram,std::uint32_t owner) {
    // Reconstruct from the list on the restored stack, never a synthetic
    // entry hook. A failed check must not publish even a temporary owner.
    const Binding candidate{owner,serial_+1,true};
    if(!supported_ || live_.active || !checkpoint_list(ram,candidate))return false;
    serial_=candidate.generation;
    bind(candidate);
    return true;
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
bool selector_ready(Ram ram,Binding live,Read read,const LiveList &now,bool cancelling,unsigned) {
    return ram.range(read.stack,76) && read.stack+128==live.owner &&
        ram.u32(read.stack+32)==0x31ade8 && ram.u32(read.stack+48)==0x2c490c &&
        ram.u32(read.stack+72)==0x13ccf8 &&
        (cancelling || static_cast<std::int32_t>(ram.u32(live.owner+29436))==now.records.id(now.selected));
}
} // namespace ps2::at1_items_pointer
