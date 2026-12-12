#pragma once
#include "at1_list_pointer.hpp"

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
using at1_pointer::Update;
using at1_pointer::Read;
using Action=at1_pointer::ListAction;
using Snapshot=at1_pointer::ListSnapshot<Binding,10>;
using LiveList=at1_pointer::InventoryView<Binding>;
inline at1_pointer::ListReturns draw_returns(Binding) {
    return {0x31ae04,0x312cb8};
}
bool read_list(SourceRamView,Binding,LiveList &,bool allow_empty=false);
inline bool valid_update(Binding,Update call) { return call.pc==0x3132e8; }
bool selector_ready(SourceRamView,Binding,Read,const LiveList &,bool cancelling,unsigned original);
class Bridge : public at1_pointer::ListBridge<Binding,10,2416> {
    std::uint64_t serial_{};
public:
    using ListBridge::ListBridge;
    // Exact native observations. 317488 after registration; 312ec8 stage init;
    // 313558 (r14 return value): -1 continues, anything else suspends recipe;
    // 317490 retires BEFORE free. Call reset on reset/load/unwind/boot change.
    bool lifetime(std::uint32_t pc, std::uint32_t owner, int result = -1);
};
enum class Seam { allocation_ready, recipe_enter, recipe_return, allocation_retire,
                  list_begin, row_rendered, list_rendered, before_mapping };
} // namespace ps2::at1_recipe_pointer
