#include "at1_crafting_pointer.hpp"
#include <cmath>

namespace ps2::at1_crafting_pointer {
namespace {
constexpr std::array<std::uint32_t, 14> titles{
    0xa293e0, 0xa79428, 0xa79430, 0xa79438, 0xa293f0, 0xa79440, 0xa79448,
    0xa29400, 0xa79450, 0xa79458, 0xa29410, 0xa29420, 0xa29430, 0xa79460};
bool same(Rect a, Rect b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
bool same_surface(const Snapshot &a, const Snapshot &b) {
    if (!(a.binding == b.binding) || a.count != b.count || a.count < 1 || a.count > 8 ||
        a.craft_guard != b.craft_guard || a.selector_flags != b.selector_flags || !same(a.native_bounds,b.native_bounds) ||
        a.viewport.left != b.viewport.left || a.viewport.top != b.viewport.top ||
        a.viewport.width != b.viewport.width || a.viewport.height != b.viewport.height ||
        a.viewport.revision != b.viewport.revision) return false;
    for (int i=0; i<a.count; ++i)
        if (!same(a.items[i].rect,b.items[i].rect) || a.items[i].source != b.items[i].source ||
            a.items[i].action_id != b.items[i].action_id || a.items[i].flags != b.items[i].flags) return false;
    return true; // frame and current focus may legitimately change during a click
}
bool layout(::at1::source_ui::SourceRamView r, Binding b, Rect bounds, Snapshot &s) {
    const std::uint64_t n=b.menu;
    if (b.consumer != Consumer::main_menu || !b.active || !b.generation || b.mode < 0 || b.mode > 2 ||
        !r.range(n,1264) || !r.range(0xd06070,1) ||
        !r.eq32(n,menu_template) || !r.eq32(n+4,34) || !r.eq32(n+8,50) ||
        !r.eq32(n+16,1) || !r.eq32(n+20,0) || !r.eq32(n+24,std::uint32_t(n+1120)) ||
        !r.eq32(n+1076,0x3f800000) || r[n+1070] != 128 ||
        !same(bounds,{0,0,191,26})) return false;
    std::uint32_t count;
    unsigned flags,selected;
    if (!r.read_u32(n+12,count) || count < 1 || count > 8 || !r.eq32(n+1116,count) ||
        !r.eq16(n+1052,count) || !r.eq16(n+1054,1) || !r.eq16(n+1056,0) ||
        !r.read_u16(n+1058,selected) || selected >= count || !r.read_u16(n+1064,flags) ||
        (flags & 0x300) != 0x300) return false;
    // The post-draw bounding box alone cannot bless a reused/mutated shared template.
    constexpr std::array<std::uint32_t,3> sprites{0x412270,0x4122c0,0x412220};
    for (unsigned k=0;k<3;++k) {
        const auto a=menu_template+k*48;
        if (!r.eq32(a,sprites[k]) || !r.eq16(a+4,0) || !r.eq16(a+6,0) ||
            !r.eq16(a+12,25) || !r.eq32(a+16,190) || !r.eq32(a+20,k==2?23:25)) return false;
    }
    if (!r.eq32(menu_template+144,0x411100) || !r.eq16(menu_template+148,10) ||
        !r.eq16(menu_template+150,2) || !r.eq16(menu_template+156,15) ||
        !r.eq32(menu_template+192,0)) return false;
    std::array<int,8> ids{};
    for (unsigned i=0;i<count;++i) {
        unsigned id;
        if (!r.read_u16(n+1080+i*2,id) || id < 4 || id > 17) return false;
        ids[i]=int(id);
    }
    // Admit exactly builder order, preserving optional native additions. Do not invent
    // a missing ID or rerun eligibility functions with side effects. ID14's byte guard
    // is independently rechecked on capture AND input, not merely when list was built.
    unsigned j=0;
    auto take=[&](int id) { if (j>=count || ids[j]!=id) return false; ++j; return true; };
    auto optional=[&](int id) { if (j<count && ids[j]==id) ++j; };
    if (b.mode==0) {
        if (!take(4)) return false;
        optional(5);
        for (int id : {6,8,9,7,10,11}) if (!take(id)) return false;
    } else {
        if (b.mode==1 && !take(17)) return false;
        if (r[0xd06070] && !take(14)) return false;
        optional(15);
        for (int id : {16,12,13}) if (!take(id)) return false;
    }
    if (j!=count || 50+count*26 > 448) return false;
    s.binding=b; s.native_bounds=bounds; s.count=int(count); s.selected=int(selected);
    s.craft_guard=b.mode==0?0:r[0xd06070]; s.selector_flags=std::uint16_t(flags);
    for (unsigned i=0;i<count;++i) {
        const auto id=unsigned(ids[i]), source=titles[id-4];
        const auto a=n+1120+i*8;
        if (!r.eq32(0x890b40+id*8-32,source) || !r.range(source,2) ||
            !r.eq16(a,3) || !r.eq16(a+2,3) || !r.eq32(a+4,source)) return false;
        s.items[i]={{34,50+int(i)*26,225,50+int(i+1)*26},int(id),source,r[n+28+i]};
    }
    return true;
}
int hit(Event e, const Snapshot &s) {
    if (!::at1::ui_coordinates::source::valid(s.viewport) || !std::isfinite(e.x) || !std::isfinite(e.y)) return -1;
    const auto point = ::at1::ui_coordinates::source::to_logical(s.viewport, {e.x,e.y});
    const auto x=point.x, y=point.y;
    if (!(x>=0 && x<640 && y>=0 && y<448)) return -1;
    for (int i=0;i<s.count;++i) {
        const auto b=s.items[i].rect;
        if (x>=b.left && x<b.right && y>=b.top && y<b.bottom) return i;
    }
    return -1;
}
}
Bridge::Bridge(std::string_view hash) : enabled_(hash==retail_sha256) {}
void Bridge::cancel() { armed_ordinal_=-1; armed_={}; }
bool Bridge::capture(::at1::source_ui::SourceRamView r, Binding b, DrawCapture d,
                     Viewport v, Snapshot &out) const {
    out={};
    if (!enabled_ || d.pc!=0x2bee10 || !d.frame || !::at1::ui_coordinates::source::valid(v) || d.menu!=b.menu ||
        std::uint64_t(d.stack)+96!=b.menu || !r.eq32(std::uint64_t(d.stack)+88,0x2bf688)) return false;
    unsigned l,t,rr,bb;
    if (!r.read_u16(d.stack,l) || !r.read_u16(std::uint64_t(d.stack)+2,t) ||
        !r.read_u16(std::uint64_t(d.stack)+4,rr) || !r.read_u16(std::uint64_t(d.stack)+6,bb)) return false;
    const Rect bounds{int(std::int16_t(l)),int(std::int16_t(t)),
                      int(std::int16_t(rr))+1,int(std::int16_t(bb))+1};
    Snapshot s;
    if (!layout(r,b,bounds,s)) return false;
    s.frame=d.frame; s.viewport=v; out=s; return true;
}
bool Bridge::cancel_input(Event e, const Snapshot &s, Binding live,
                          ::at1::source_ui::SourceRamView r, SelectorCall call) const {
    Snapshot now;
    if (!enabled_ || e.kind!=EventKind::cancel || !s.frame || e.frame!=s.frame ||
        e.viewport_revision!=s.viewport.revision || !(live==s.binding) ||
        call.pc!=0x11e830 || call.return_pc!=0x2bec6c ||
        std::uint64_t(call.stack)+16!=live.menu || std::uint64_t(live.menu)+28!=call.selector ||
        !r.eq32(call.stack,0x2bf5b0) || !layout(r,live,s.native_bounds,now)) return false;
    now.viewport=s.viewport;
    return (now.selector_flags&0x400) && now.selected==s.selected && same_surface(now,s);
}
Action Bridge::handle(Event e, const Snapshot &s, Binding live, ::at1::source_ui::WritableSourceRamView r,
                      SelectorCall call) {
    if (e.kind==EventKind::cancel) { cancel(); return {}; }
    Snapshot now;
    if (!enabled_ || (e.kind!=EventKind::move && e.kind!=EventKind::primary_down && e.kind!=EventKind::primary_up) ||
        !s.frame || e.frame!=s.frame || e.viewport_revision!=s.viewport.revision ||
        !(live==s.binding) || call.pc!=0x11e830 || call.return_pc!=0x2bec6c ||
        std::uint64_t(call.stack)+16!=live.menu || std::uint64_t(live.menu)+28!=call.selector ||
        !r.eq32(call.stack,0x2bf5b0) || !layout(r,live,s.native_bounds,now)) { cancel(); return {}; }
    now.viewport=s.viewport;
    if (!same_surface(now,s)) { cancel(); return {}; }
    const int i=hit(e,s);
    if (i<0 || !(now.items[i].flags&1)) { cancel(); return {}; }
    bool confirm=false;
    if (e.kind==EventKind::primary_down) {
        if (armed_ordinal_!=-1) { cancel(); return {}; }
        armed_=s; armed_ordinal_=i;
    } else if (e.kind==EventKind::primary_up) {
        confirm=armed_ordinal_==i && same_surface(armed_,s) && (now.items[i].flags&2);
        cancel();
        if (!confirm) return {};
    }
    const auto address=live.menu+1058;
    r.store_u16(address, static_cast<std::uint16_t>(i));
    return {confirm?ActionKind::confirm:ActionKind::focus,i,now.items[i].action_id,
            call.selector,address,confirm?0x2000u:0u};
}
} // namespace ps2::at1_crafting_pointer

