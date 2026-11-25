#pragma once
#include "at1_pointer.hpp"

namespace ps2 { struct Cpu; }
namespace ps2::at1_items_pointer {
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
struct Row {
    Rect rect{};
    int ordinal{-1}, item_id{-1};
};
struct Snapshot {
    Binding binding{};
    Viewport viewport{};
    std::uint64_t frame{};
    int count{}, scroll{}, visible{}, selected{}, mode{}, category{};
    std::uint16_t selector_flags{};
    std::array<std::int16_t, 566> ids{}, eligibility{};
    std::array<std::uint8_t, 566> flags{};
    std::array<std::uint8_t, 18112> customization{}; // actual L+2304..L+20416 storage
    std::array<Row, 10> rows{};
    std::array<std::uint32_t, 7> layout{};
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
class Bridge {
public:
    explicit Bridge(std::string_view computed_boot_elf_sha256 = {});
    // Ready after original Items framework callback registration; retire before stack restoration.
    bool lifetime(std::uint32_t pc, std::uint32_t owner, int result = -1);
    Binding binding() const { return live_; }
    bool active(std::span<const std::uint8_t>) const;
    // Cancel-only empty inventory snapshot; never authorizes a row hit or setter.
    bool empty_active(std::span<const std::uint8_t>) const;
    bool empty_snapshot(std::span<const std::uint8_t>,std::uint64_t,Viewport,Snapshot&) const;
    void reset();
    void cancel_actions(); // retire old hits without aborting the next source draw
    void cancel();
    bool begin_draw(Binding live, std::uint64_t frame, Viewport viewport);
    bool row_draw(std::span<const std::uint8_t> ram, RowDraw draw);
    bool finish_draw(std::span<const std::uint8_t> ram, FinishDraw draw, Snapshot &out);
    // EE thread, using the actual presented immutable snapshot. Host owns focus,
    // presentation freshness, viewport revision and exclusive modal arbitration.
    Action handle(Event event, const Snapshot &presented, Binding live,
                  std::span<const std::uint8_t> ram, Update call);
    // One non-wrapping native list step while the pointer is over a proven row.
    // Does not arm confirmation; the original setter owns scroll/cache changes.
    Action scroll(Event, int direction, const Snapshot &, Binding,
                  std::span<const std::uint8_t>, Update);
    bool cancel_input(Event, const Snapshot &, Binding, std::span<const std::uint8_t>, Update);
    bool cancel_pending() const { return pending_row_==-2; }
    // Identity unless a coordinate confirm was requested AND the ORIGINAL setter
    // and selected-ID consumer have now run. Never modifies global 0xadea30.
    std::uint32_t pressed_read(std::span<const std::uint8_t> ram, Binding live,
                               Read read, std::uint32_t original_word);
private:
    bool supported_{}, drawing_{}, draw_failed_{};
    std::uint32_t allocation_{};
    std::uint64_t serial_{};
    Binding live_{};
    Snapshot staged_{}, armed_{}, pending_{};
    std::array<bool, 10> seen_{};
    int armed_row_{-1}, pending_row_{-1};
};
} // namespace ps2::at1_items_pointer
