#pragma once
#include "at1_inventory_pointer.hpp"

namespace ps2 { struct Cpu; }
namespace ps2::at1_items_pointer {
using ::at1::source_ui::SourceRamView;
using at1_pointer::Rect;
using at1_pointer::Viewport;
using at1_pointer::Event;
using at1_pointer::EventKind;
using at1_pointer::ActionKind;
inline constexpr auto retail_sha256 = at1_pointer::retail_sha256;
struct Binding {
    std::uint32_t owner{}; // Items stack owner from original 0x2c5408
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
    int count{}, scroll{}, visible{}, selected{}, mode{}, category{};
    std::uint16_t selector_flags{};
    std::array<std::uint32_t, 7> layout{};
};
struct Snapshot : at1_pointer::ListSnapshot<ListState,10> {};
// Includes complete native mapping/eligibility/layout/viewport, not selection.
bool same_surface(const Snapshot &, const Snapshot &);
struct Action {
    ActionKind kind{};
    int ordinal{-1}, item_id{-1};
    std::uint32_t setter_pc{}, widget{};
    // REQUEST, not a RAM write: invoke ORIGINAL 0x142f00(G, ordinal), then
    // refresh c.r[15] from s16[G+1088] before continuing PRE 0x2c4ca8.
    // Preserve original CPU continuation/registers and native budget/yield rules.
};
using LiveList=at1_pointer::InventoryView<ListState>;
bool read_list(SourceRamView,Binding,LiveList &,bool allow_empty=false);
bool same_header(const ListState &,const ListState &);
inline bool valid_update(Binding,Update call) { return call.pc==0x2c4ca8; }
bool selector_ready(SourceRamView,Binding,Read,const LiveList &,bool cancelling,unsigned original);
class Bridge : public at1_pointer::InventoryBridge<ListState,Snapshot,Action,{2704,0x2c497c}> {
public:
    using InventoryBridge::InventoryBridge;
    // Ready after original Items framework callback registration; retire before stack restoration.
    bool lifetime(std::uint32_t pc, std::uint32_t owner, int result = -1);
    bool active(SourceRamView) const;
    // Cancel-only empty inventory snapshot; never authorizes a row hit or setter.
    bool empty_active(SourceRamView) const;
    bool empty_snapshot(SourceRamView,std::uint64_t,Viewport,Snapshot&) const;
};
} // namespace ps2::at1_items_pointer
