#pragma once
#include "at1_source_ram_view.hpp"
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
struct Binding {
    std::uint32_t owner{}; // Items stack owner from original 0x2c5408
    std::uint64_t generation{};
    bool active{};
    bool operator==(const Binding &) const = default;
};
struct RowDraw {
    std::uint32_t pc{}, stack{}, sprite{}; // PRE 0x117e68: sp, r21
};
struct FinishDraw {
    std::uint32_t pc{}, widget{}, stack{}; // PRE 0x142704: r17=G, sp
};
struct Update {
    std::uint32_t pc{}, owner{}; // PRE 0x2c4ca8: r17=owner; BEFORE latched r15 is consumed
};
struct Read {
    std::uint32_t pc{}, selector{}, stack{}, return_pc{};
    // READ 0x11e870: a0=G+58, sp=owner-128, ra=0x1422b0
};
using Row = at1_pointer::ListRow;
struct ListState {
    Binding binding{};
    int count{}, scroll{}, visible{}, selected{}, mode{}, category{};
    std::uint16_t selector_flags{};
    std::array<std::uint32_t, 7> layout{};
};
struct Snapshot : ListState {
    Viewport viewport{};
    std::uint64_t frame{};
    ::at1::source_ui::ListRecords records;
    std::array<Row, 10> rows{};
};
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
class Bridge : public at1_pointer::ListBridge<Snapshot, Action> {
public:
    explicit Bridge(std::string_view sha = {});
    // Ready after original Items framework callback registration; retire before stack restoration.
    bool lifetime(std::uint32_t pc, std::uint32_t owner, int result = -1);
    Binding binding() const { return live_; }
    bool active(SourceRamView) const;
    // Cancel-only empty inventory snapshot; never authorizes a row hit or setter.
    bool empty_active(SourceRamView) const;
    bool empty_snapshot(SourceRamView,std::uint64_t,Viewport,Snapshot&) const;
    void reset();

    bool row_draw(SourceRamView ram, RowDraw draw);
    bool finish_draw(SourceRamView ram, FinishDraw draw, Snapshot &out);
    // EE thread, using the actual presented immutable snapshot. Host owns focus,
    // presentation freshness, viewport revision and exclusive modal arbitration.
    Action handle(Event event, const Snapshot &presented, Binding live,
                  SourceRamView ram, Update call);
    // One non-wrapping list step over the presented list, including row gaps.
    // Does not arm confirmation; the original setter owns scroll/cache changes.
    Action scroll(Event, int direction, const Snapshot &, Binding,
                  SourceRamView, Update, int from=-1);
    bool cancel_input(Event, const Snapshot &, Binding, SourceRamView, Update);
    // Identity unless a coordinate confirm was requested AND the ORIGINAL setter
    // and selected-ID consumer have now run. Never modifies global 0xadea30.
    std::uint32_t pressed_read(SourceRamView ram, Binding live,
                               Read read, std::uint32_t original_word);
private:
    std::uint32_t allocation_{};
    std::uint64_t serial_{};
};
} // namespace ps2::at1_items_pointer
