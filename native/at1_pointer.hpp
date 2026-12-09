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
    bool selectable{}, confirmable{};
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
enum class EventKind { move, primary_down, primary_up, cancel };
struct Event {
    EventKind kind{EventKind::cancel};
    double x{}, y{};
    std::uint64_t frame{}, viewport_revision{};
};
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
                  ::at1::source_ui::WritableSourceRamView ram, std::uint32_t selector);
    void cancel();
private:
    bool enabled_{};
    Binding armed_{};
    int armed_item_{-1};
    std::uint64_t armed_viewport_{};
};
} // namespace ps2::at1_pointer
