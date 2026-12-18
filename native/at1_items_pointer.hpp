#pragma once
#include "at1_list_pointer.hpp"

namespace ps2 { struct Cpu; }
namespace ps2::at1_items_pointer {
using ::at1::source_ui::SourceRamView;
using at1_pointer::Rect;
using at1_pointer::Viewport;
using at1_pointer::Event;
using at1_pointer::EventKind;
using at1_pointer::ActionKind;
inline constexpr auto retail_sha256 = at1_pointer::retail_sha256;
inline bool lifetime_site(SourceRamView ram,unsigned pc) {
    return (pc==0x2c54a4 && ram.eq32(pc,0x03a0202d)) ||
           (pc==0x2c54bc && ram.eq32(pc,0x2e100001));
}
struct Binding {
    std::uint32_t owner{}; // Items stack owner from original 0x2c5408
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
    return {0x31ae04,0x2c497c};
}
bool read_list(SourceRamView,Binding,LiveList &,bool allow_empty=false);
bool checkpoint_list(SourceRamView,Binding);
inline bool valid_update(Binding,Update call) { return call.pc==0x2c4ca8; }
bool selector_ready(SourceRamView,Binding,Read,const LiveList &,bool cancelling,unsigned original);
class Bridge : public at1_pointer::ListBridge<Binding,10,2704> {
    std::uint64_t serial_{};
public:
    using ListBridge::ListBridge;
    // Ready after original Items framework callback registration; retire before stack restoration.
    bool lifetime(std::uint32_t pc, std::uint32_t owner, int result = -1);
    // Only after the enclosing menu and framework stack have been checked.
    bool restore_checkpoint(SourceRamView, std::uint32_t owner);
    bool active(SourceRamView) const;
    // Cancel-only empty inventory snapshot; never authorizes a row hit or setter.
    bool empty_active(SourceRamView) const;
    bool empty_snapshot(SourceRamView,std::uint64_t,Viewport,Snapshot&) const;
};
} // namespace ps2::at1_items_pointer
