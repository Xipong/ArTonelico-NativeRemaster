#include "at1_confirmation.hpp"

namespace ps2::at1_confirmation {
using Shop=at1_shop_pointer::Binding;
unsigned widget(const Binding &b) {
    if (const auto *shop=std::get_if<Shop>(&b)) return shop->owner+1048;
    return std::get<at1_items_pointer::Binding>(b).owner+28224;
}
namespace {
unsigned draw_return(const Binding &b) { return std::holds_alternative<Shop>(b)?0x2dbd1c:0x2c49a0; }
constexpr unsigned table=0x417c30,record=table+96;
bool state(Ram r,const Binding &binding,Snapshot &out) {
    if (!r.range(table,240)) return false;
    const auto v=widget(binding),s=v+28;
    if (const auto *shop=std::get_if<Shop>(&binding)) {
        const auto o=shop->owner,phase=shop->phase;
        if (!at1_shop_pointer::owns(r,*shop,at1_shop_pointer::Widget::confirmation) ||
            r.u32(o+432+phase*4)!=(phase==1?0x2dbfd0u:phase==7?0x2dc770u:0x2dd124u) || r.s16(o+2208)!=2) return false;
        if (phase!=1) {
            if (r.s16(o+73440)<1 || r.s16(o+73440)>99 || !at1_shop_pointer::read_item(r,o,out.item)) return false;
            std::ranges::copy(r.read(o+73360,88),out.quantity.begin());
        }
        out.selector_status=r.u16(s+1038)&0xfff3;
        std::ranges::copy(r.read(o+2128,16),out.labels.begin());
        for (unsigned i=0;i<2;++i) {
            out.results[i]=r.u16(o+2192+2*i);
            if ((r[s+i]&~3) || out.results[i]>1) return false;
        }
        if (out.results[0]==out.results[1]) return false;
    } else {
        const auto &b=std::get<at1_items_pointer::Binding>(binding);
        const auto o=b.owner;
        if (!b.active || !b.generation || (o&15) || !r.range(o,29472) ||
            r.u16(o)!=1 || r.u16(o+2)!=1 || r.u32(o+1032)!=2 || r.u16(o+834) || r.u32(o+8)!=o ||
            r.u32(o+20)!=0x2c48ec || r.u32(o+24)!=0x2c492c || r.u32(o+36)!=0x2c514c || r.u32(o+436)!=0x2c5204) return false;
        out.item={r.u32(o+29436),r.u32(o+29308),r.u32(o+29316)};
    }
    const int selected=r.s16(s+1030);
    if (selected<0 || selected>1 || r.s16(s+1024)!=2 || r.s16(s+1026)!=1 || r.s16(s+1028) || !(r.u16(s+1036)&0x100) ||
        r.u32(v)!=table || r.u32(v+12)!=2 || r.u32(v+16)!=1 || r.u32(v+20) || r.u32(v+24)!=v+1080 ||
        r[v+1070]!=128 || r.u32(v+1076)!=0x3f800000) return false;
    if (r.u32(record)!=0x412220 || r.s16(record+4) || r.s16(record+6) || r.s16(record+8) ||
        r.u16(record+12)!=25 || r.u32(record+16)!=190 || r.u32(record+20)!=23) return false;
    out.binding=binding;
    out.selected=selected;
    out.selector_flags=r.u16(s+1036);
    out.layout={r.u32(v+4),r.u32(v+8)};
    out.enabled={r[s],r[s+1]};
    return true;
}
}
bool active(Ram r,at1_items_pointer::Binding b) { Snapshot now; return state(r,b,now); }
bool matches(Ram r,const Snapshot &image,int selected) {
    Snapshot now;
    return state(r,image.binding,now) && (selected==-1 || now.selected==selected) && now==image;
}
bool same_surface(const Snapshot &a,const Snapshot &b) {
    return a==b && a.viewport==b.viewport && a.rows==b.rows;
}
bool Bridge::begin(Ram r,Binding b,std::uint64_t frame,Viewport view,unsigned object,unsigned caller) {
    staged_={};
    if (!supported_ || !frame || !valid(view) || object!=widget(b) || caller!=draw_return(b) || !state(r,b,staged_)) return false;
    staged_.frame=frame;
    staged_.viewport=view;
    return true;
}
bool Bridge::row(Ram r,unsigned sp,unsigned descriptor) {
    auto fail=[&]{cancel();return false;};
    if (!staged_.frame || descriptor!=record || !r.range(sp,2480) || !matches(r,staged_,staged_.selected) ||
        r.u32(sp+2216)!=0x1163f4 || r.u32(sp+2256)!=0x11907c || r.u32(sp+2272)!=0x2bedf4 ||
        r.u32(sp+2376)!=draw_return(staged_.binding) || r.u32(sp+2224)!=widget(staged_.binding)) return fail();
    const unsigned i=r.u32(sp+2232),p=sp+1696;
    if (i>1 || staged_.rows[i].right || r.u32(p+24)!=0x412220 || r.u32(p+8)!=190*16 ||
        (r.u32(p+28)&7)!=5 || r.s16(p+20)) return fail();
    const int x=r.s32(p),y=r.s32(p+4),left=x/16-1728,top=y/16-1824;
    if ((x&15) || (y&15) || left!=int(staged_.layout[0]) || left<0 || top<0 || left+190>640 || top+23>448) return fail();
    staged_.rows[i]={left,top,left+190,top+23};
    return true;
}
bool Bridge::finish(Ram r,unsigned sp,unsigned object,Snapshot &out) {
    if (!staged_.frame || !staged_.rows[0].right || staged_.rows[0].bottom>staged_.rows[1].top ||
        object!=widget(staged_.binding) || !r.range(sp,96) || r.u32(sp+88)!=draw_return(staged_.binding) ||
        !matches(r,staged_,staged_.selected)) {
        cancel();
        out={};
        return false;
    }
    out=staged_;
    cancel();
    return true;
}
int Bridge::hit(Ram r,Binding b,const Snapshot &image,double x,double y,std::uint64_t revision) const {
    if (!supported_ || b!=image.binding || !matches(r,image)) return -1;
    return at1_pointer::hit_enabled(image.rows,image.enabled,image.viewport,x,y,revision);
}
}
