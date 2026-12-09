#pragma once
#include "at1_inventory_pointer.hpp"

namespace ps2::at1_recipe_pointer {
using ::at1::source_ui::SourceRamView;
using at1_pointer::Rect;
using at1_pointer::Viewport;
using at1_pointer::Event;
using at1_pointer::EventKind;
using at1_pointer::ActionKind;
inline constexpr auto retail_sha256 = at1_pointer::retail_sha256;
struct Binding {
    std::uint32_t owner{}; // R, allocation from 0x31741c, never EVD/main-menu
    std::uint64_t generation{};
    bool active{};
    bool operator==(const Binding &) const = default;
};
using at1_pointer::RowDraw;
using at1_pointer::FinishDraw;
using at1_pointer::Update;
using at1_pointer::Read;
using Row = at1_pointer::ListRow;
struct ListState {
    Binding binding{};
    int count{}, scroll{}, visible{}, selected{}, mode{};
    std::uint16_t selector_flags{};
    std::array<std::uint32_t, 7> layout{};
};
struct Snapshot : at1_pointer::ListSnapshot<ListState,10> {};
// Includes complete native mapping/eligibility/layout/viewport, not selection.
bool same_surface(const Snapshot &, const Snapshot &);
struct Action {
    ActionKind kind{};
    int ordinal{-1}, recipe_id{-1};
    std::uint32_t setter_pc{}, widget{};
    // REQUEST, not a RAM write: invoke ORIGINAL 0x142f00(G, ordinal), then
    // refresh c.r[15] from s16[G+1088] before continuing PRE 0x3132e8.
    // Preserve original CPU continuation/registers and native budget/yield rules.
};
using LiveList=at1_pointer::InventoryView<ListState>;
bool read_list(SourceRamView,Binding,LiveList &);
bool same_header(const ListState &,const ListState &);
class Bridge : public at1_pointer::InventoryBridge<ListState,Snapshot,Action,{2416,0x312cb8,0x3132e8}> {
public:
    using InventoryBridge::InventoryBridge;
    // Exact native observations. 317488 after registration; 312ec8 stage init;
    // 313558 (r14 return value): -1 continues, anything else suspends recipe;
    // 317490 retires BEFORE free. Call reset on reset/load/unwind/boot change.
    bool lifetime(std::uint32_t pc, std::uint32_t owner, int result = -1);
    bool cancel_input(Event event, const Snapshot &presented, Binding live,
                      SourceRamView ram, Update call);
    // Identity unless a coordinate confirm was requested AND the ORIGINAL setter
    // and selected-ID consumer have now run. Never modifies global 0xadea30.
    std::uint32_t pressed_read(SourceRamView ram, Binding live,
                               Read read, std::uint32_t original_word);
};
enum class Seam { allocation_ready, recipe_enter, recipe_return, allocation_retire,
                  list_begin, row_rendered, list_rendered, before_mapping };
} // namespace ps2::at1_recipe_pointer
