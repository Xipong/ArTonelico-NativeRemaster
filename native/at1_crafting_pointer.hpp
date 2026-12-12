#pragma once
#include "at1_pointer.hpp"
#include "at1_source_ram_view.hpp"

// Source-bound main-menu route, INCLUDING entry to Glassmerk (action 14).
// Recipe consumers deliberately fail closed: they are NOT the EVD/menu layout.
namespace ps2::at1_crafting_pointer {
using at1_pointer::Rect;
using at1_pointer::Viewport;
using at1_pointer::Event;
using at1_pointer::EventKind;
using at1_pointer::ActionKind;
inline constexpr auto retail_sha256 = at1_pointer::retail_sha256;
inline constexpr std::uint32_t menu_template=0x417c30;

// The sprite and text writers both reach this 116588 frame from the same
// row invocation. Other readers of 417C30 keep their original placement.
inline bool field_menu_row(::at1::source_ui::SourceRamView r,unsigned sp,unsigned descriptor) {
    constexpr unsigned widget_frame=2224,list_frame=48,pixel_frame=16;
    const unsigned menu=sp+widget_frame+list_frame+pixel_frame+96;
    return !(sp&15) && r.range(sp,widget_frame+list_frame+pixel_frame+96+12) &&
        descriptor>=menu_template && descriptor<menu_template+4*48 && (descriptor-menu_template)%48==0 &&
        r.u32(sp+2216)==0x1163f4 && r.u32(sp+2256)==0x11907c && r.u32(sp+2272)==0x2bedf4 &&
        r.u32(menu-8)==0x2bf688 && r.u32(menu)==menu_template && r.u32(menu+4)==34 && r.u32(menu+8)==50;
}
enum class Consumer { unsupported, main_menu, recipe };
struct Binding {
    std::uint32_t menu{};         // N: actual stack owner of 0x2bf4ec
    std::uint64_t generation{};   // external native setup/resume lifetime, not address
    int mode{-1};                // original argument of 0x2bf064: ONLY 0,1,2
    Consumer consumer{Consumer::unsupported};
    bool active{};               // false during recursion, modal handoff, close/reset
    bool operator==(const Binding &) const = default;
};
struct DrawCapture {
    std::uint32_t pc{}, menu{}, stack{};
    std::uint64_t frame{}; // PRE L_002BEE10; r16=N, r29=N-96
};
struct SelectorCall {
    std::uint32_t pc{}, selector{}, stack{}, return_pc{};
    // PRE L_0011E830: a0=N+28, sp=N-16, ra=0x2bec6c.
};
struct Item {
    Rect rect{};                  // half-open native 640x448
    int action_id{-1};            // actual N+1080+2*ordinal, NOT host ordinal
    std::uint32_t source{};
    std::uint8_t flags{};         // bit0 selectable; bit1 independently confirmable
    bool operator==(const Item &) const = default;
};
struct Snapshot {
    Binding binding{};
    Viewport viewport{};
    std::uint64_t frame{};
    Rect native_bounds{};
    int count{}, selected{};
    std::uint8_t craft_guard{};
    std::uint16_t selector_flags{};
    std::array<Item, 8> items{};   // builder mode0 max8, mode1 max6, mode2 max5
};
inline bool same_surface(const Snapshot &a, const Snapshot &b) {
    return a.craft_guard==b.craft_guard && a.selector_flags==b.selector_flags &&
        at1_pointer::same_rows(a,b);
}
struct Action {
    ActionKind kind{};
    int ordinal{-1}, action_id{-1};
    std::uint32_t selector{}, focus_address{}, pressed_mask{};
    // Only N+1058 is written. 0x2000 is scoped original-selector input INTENT,
    // never native return=1, global LMB mapping, result, inventory or craft success.
};
class Bridge {
public:
    explicit Bridge(std::string_view independently_computed_boot_elf_sha256);
    bool capture(::at1::source_ui::SourceRamView ram, Binding binding,
                 DrawCapture draw, Viewport viewport, Snapshot &out) const;
    Action handle(Event event, const Snapshot &presented, Binding live,
                  ::at1::source_ui::WritableSourceRamView ram, SelectorCall call) const;
    bool cancel_input(Event event, const Snapshot &presented, Binding live,
                      ::at1::source_ui::SourceRamView ram, SelectorCall call) const;
private:
    bool current(Event, const Snapshot &, Binding, ::at1::source_ui::SourceRamView,
                 SelectorCall, Snapshot &) const;
    bool enabled_{};
};
} // namespace ps2::at1_crafting_pointer
