#pragma once
#include "at1_ui_coordinates.hpp"
#include "at1_source_ram_view.hpp"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

// Exact-retail EVD choices ONLY. No SDL, game calls, global pad writes or crafting.
namespace ps2::at1_pointer {
inline constexpr std::string_view retail_sha256 =
    "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
using Rect = ::at1::ui_coordinates::source::Rect;
using Viewport = ::at1::ui_coordinates::source::Viewport;
// Retail pad latch: both zero before initialization and FFFF0000 with all
// buttons released are neutral. Actual button activity wins over the pointer.
constexpr bool pad_activity(std::uint32_t pressed,std::uint32_t held) {
    return pressed || (held && held!=0xffff0000u);
}
struct Binding {
    std::uint32_t descriptor{};
    std::uint64_t generation{}; // parent owns setup-entry/reload/free/reset invalidation
    int group{-1};             // -1/-2 and all other consumers deliberately unsupported
    bool operator==(const Binding &) const = default;
};
struct DrawCapture {
    std::uint32_t pc{}, menu{}, stack{};
    std::uint64_t frame{};
    // At L_002BEE10, BEFORE original instruction: menu=r16, stack=r29.
    // Parent publishes only after this completed native draw is actually presented.
};
struct Item {
    Rect rect{};
    std::uint32_t source{};
    std::uint8_t flags{};
    bool operator==(const Item &) const = default;
};
struct Snapshot {
    Binding binding{};
    Viewport viewport{};
    std::uint64_t frame{};
    std::uint32_t menu{};
    Rect native_bounds{}; // original inclusive bounds copied as half-open
    int count{}, selected{};
    std::array<Item, 9> items{};
};
enum class EventKind { move, primary_down, cancel };
struct Event {
    EventKind kind{EventKind::cancel};
    double x{}, y{};
    std::uint64_t frame{}, viewport_revision{};
};
// Choice and main-menu rows share the native selector and frame layout.
// Focus can advance between presentation and input without changing the rows.
template<class Menu>
bool same_rows(const Menu &a, const Menu &b) {
    return a.binding==b.binding && a.viewport==b.viewport && a.native_bounds==b.native_bounds &&
        a.count>0 && a.count==b.count && std::size_t(a.count)<=a.items.size() &&
        std::equal(a.items.begin(),a.items.begin()+a.count,b.items.begin());
}
inline bool same_surface(const Snapshot &a, const Snapshot &b) {
    return a.menu==b.menu && same_rows(a,b);
}
template<class Menu>
int hit_row(Event e, const Menu &s) {
    namespace ui=::at1::ui_coordinates::source;
    if (!ui::valid(s.viewport)) return -1;
    const auto point=ui::to_logical(s.viewport,{e.x,e.y});
    if (!ui::contains({0,0,640,448},point)) return -1;
    for (int i=0;i<s.count;++i)
        if (ui::contains(s.items[i].rect,point)) return i;
    return -1;
}
// Ambiguous overlapping hits are never resolved by draw order.
template<std::size_t N>
int hit_enabled(const std::array<Rect,N> &rows,const std::array<std::uint8_t,N> &flags,
                Viewport view,double x,double y,std::uint64_t revision) {
    if (revision!=view.revision || !valid(view) || !std::isfinite(x) || !std::isfinite(y)) return -1;
    const auto point=::at1::ui_coordinates::source::to_logical(view,{x,y});
    int hit=-1;
    for (unsigned i=0;i<N;++i) if (contains(rows[i],point)) {
        if (hit!=-1) return -1;
        hit=int(i);
    }
    return hit>=0 && (flags[hit]&1) ? hit : -1;
}
inline bool row_template(::at1::source_ui::SourceRamView r, unsigned base, unsigned width) {
    constexpr std::array<unsigned,3> sprites{0x412270,0x4122c0,0x412220};
    for (unsigned k=0;k<3;++k) {
        const auto a=base+k*48;
        if (!r.eq32(a,sprites[k]) || !r.eq16(a+4,0) || !r.eq16(a+6,0) ||
            !r.eq16(a+12,25) || !r.eq32(a+16,width) || !r.eq32(a+20,k==2?23:25)) return false;
    }
    return r.eq32(base+144,0x411100) && r.eq16(base+148,10) && r.eq16(base+150,2) &&
        r.eq16(base+156,15) && r.eq32(base+192,0);
}
inline bool row_bounds(::at1::source_ui::SourceRamView r, std::uint64_t sp, Rect &bounds) {
    unsigned l,t,x,y;
    if (!r.read_u16(sp,l) || !r.read_u16(sp+2,t) || !r.read_u16(sp+4,x) || !r.read_u16(sp+6,y)) return false;
    bounds={std::int16_t(l),std::int16_t(t),std::int16_t(x)+1,std::int16_t(y)+1};
    return true;
}
struct ListRow {
    Rect rect{};
    int ordinal{-1}, id{-1};
    bool operator==(const ListRow &) const = default;
};

template<class List>
bool same_list_surface(const List &a, const List &b) {
    return a.viewport == b.viewport && a.records == b.records &&
        a.visible >= 0 && std::size_t(a.visible) <= a.rows.size() &&
        a.visible == b.visible && std::equal(a.rows.begin(), a.rows.begin() + a.visible, b.rows.begin());
}

template<class List>
bool list_scroll_hit(const List &list,const Event &event) {
    if(list.visible<=0 || std::size_t(list.visible)>list.rows.size() ||
       !std::isfinite(event.x) || !std::isfinite(event.y))return false;
    auto bounds=list.rows[0].rect;
    for(int i=1;i<list.visible;++i) {
        const auto &row=list.rows[i].rect;
        bounds.left=std::min(bounds.left,row.left);bounds.top=std::min(bounds.top,row.top);
        bounds.right=std::max(bounds.right,row.right);bounds.bottom=std::max(bounds.bottom,row.bottom);
    }
    const auto point=::at1::ui_coordinates::source::to_logical(list.viewport,{event.x,event.y});
    return point.x>=bounds.left && point.x<bounds.right && point.y>=bounds.top && point.y<bounds.bottom;
}
enum class ActionKind { none, focus, confirm };
struct Action {
    ActionKind kind{};
    int item{-1};
    std::uint32_t selector{}, focus_address{}, pressed_mask{};
    // Only focus_address (menu+1058) is written by handle().
    // pressed_mask=0x2000 is an INTENT for THIS selector call, NOT a global pad write.
};
// SDL owns physical button state. One activation resolves against exactly
// one validated image and can produce only one scoped selector pulse.
template<class Menu>
Action select_row(Event e, const Menu &shown, const Menu &now,
                  ::at1::source_ui::WritableSourceRamView ram, unsigned selector) {
    if (e.kind!=EventKind::move && e.kind!=EventKind::primary_down) return {};
    const int row=hit_row(e,shown);
    if (row<0 || !(shown.items[row].flags&1)) return {};
    const bool confirm=e.kind==EventKind::primary_down && (shown.items[row].flags&2);
    const auto address=selector+1030;
    if (now.selected!=row) ram.store_u16(address,static_cast<std::uint16_t>(row));
    return {confirm ? ActionKind::confirm : ActionKind::focus,row,selector,address,confirm ? 0x2000u : 0u};
}
class Bridge {
public:
    // Caller must supply the independently COMPUTED hash of the booted ELF.
    explicit Bridge(std::string_view actual_elf_sha256);
    bool capture(::at1::source_ui::SourceRamView ram, Binding binding,
                 DrawCapture draw, Viewport viewport, Snapshot &out) const;
    // EE thread ONLY, immediately before original L_0011E830; a0=selector.
    // Revalidates live RAM and external lifetime. No mutation on refusal/miss.
    // Parent must suppress competing controller navigation/confirm for this call,
    // scope a returned confirm pulse to it, and execute the original function.
    Action handle(Event event, const Snapshot &presented, Binding live,
                  ::at1::source_ui::WritableSourceRamView ram, std::uint32_t selector) const;
private:
    bool enabled_{};
};
} // namespace ps2::at1_pointer
