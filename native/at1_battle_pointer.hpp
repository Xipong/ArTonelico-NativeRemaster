#pragma once
#include "at1_pointer.hpp"
#include "at1_source_ram_view.hpp"

namespace ps2 { struct Cpu; }
namespace ps2::at1_battle_pointer {
using at1_pointer::Rect;
using at1_pointer::Viewport;
using at1_pointer::Event;
using at1_pointer::EventKind;
using at1_pointer::ActionKind;
inline constexpr auto retail_sha256 = at1_pointer::retail_sha256;
inline constexpr std::uint32_t ring_offset = 0xc4e80;
inline constexpr std::uint32_t target_offset = 0xcce70;
using at1_pointer::pad_activity;
enum class Stage { unsupported, command, target };
struct Binding {
    std::uint32_t owner{}, actor{}; // original battle allocation B and current actor A
    std::uint64_t generation{};    // native stage4/6 setup generation, NEVER just B/address
    Stage stage{Stage::unsupported};
    bool active{};
    bool operator==(const Binding &) const = default;
};
struct Environment {
    std::uint64_t now{}, viewport_revision{}; // current EE clock, NOT collection token
    bool focused{}, exclusive{};             // false for ANY competing modal owner
    std::uint64_t input_frame{};             // event clock of a matched displayed image
};
struct Point { double x{}, y{}; bool operator==(const Point &) const = default; };
struct Quad { std::array<Point,4> strip{}; bool valid{}; bool operator==(const Quad &) const = default; };
struct Target { int id{-1}; std::uint32_t actor{}; bool operator==(const Target &) const = default; };
struct Body {
    int ordinal{-1};
    Quad quad{};
    unsigned triangles{};
};
// Sufficient to revalidate the original selector after a click or wheel event.
struct SelectorState {
    Binding binding{};
    Viewport viewport{};
    std::uint64_t frame{};
    int count{}, selected{}, turn_id{-1}, origin_x{}, origin_y{};
    std::uint32_t phase{};
    std::array<int,10> ids{};
    std::array<std::uint32_t,10> sources{};
    std::array<std::uint8_t,10> flags{};
    // Native single-enemy Attack list, in T+4 order (NOT visible actor-slot order).
    std::array<Target,8> targets{};
    std::array<int,8> horizontal_ids{};
    int target_kind{-1}, horizontal_selected{};
};
struct Snapshot : SelectorState {
    std::uint64_t owner_epoch{};
    bool viewport_matches{};
    std::array<Quad,10> icons{}; // authored projected XYZ per native ring ordinal
    Rect label{};
    bool label_valid{};
    int body_count{};
    std::array<Body,128> bodies{}; // accepted source body quads in draw order
};
// The publisher keeps immutable ACKed geometry during ordinary icon pulses.
bool same_identity_surface(const SelectorState &, const SelectorState &);
struct IconCall { std::uint32_t pc{}, ring{}, item{}, stack{}, return_pc{}; }; // PRE 2ba288
struct PrimitiveDraw {
    std::uint32_t stack{}, primitive{};
    std::array<std::array<std::uint32_t,2>,4> vertices{};
}; // completed native 12CD90 quad, after source publication succeeds
struct LabelDraw { std::uint32_t pc{}, ring{}, stack{}, return_pc{}, list{}; }; // PRE 2ba510
struct BodyEnter { std::uint32_t pc{}, actor{}, stack{}; }; // 1d573c / 1db800
// The native World or Screen writer already accepted these projected corners.
struct BodyDraw {
    std::uint32_t stack{}, sprite{}, part{};
    unsigned vertices{}, triangles{}; // bits for strip triangles; rectangle supplies both
    std::array<std::array<std::uint16_t,2>,4> points{};
    std::uint8_t alpha{};
};
struct Update { std::uint32_t pc{}, ring{}, stack{}; }; // PRE 2b9df4 r16=W / 1e2704 a0=T
struct Read {
    std::uint32_t pc{}, selector{}, stack{}, return_pc{};
}; // READ 11e870 W+40/ra2b9dfc or 1e2710 T/ra1d14f8; sp=Update.stack-16
struct Action {
    ActionKind kind{};
    int ordinal{-1}, command_id{-1};
    std::uint32_t setter_pc{}, ring{};
    int target_id{-1};
    // REQUEST only: ORIGINAL 2baa74(W,ordinal) / 1e268c(T,target_id) before selector.
    // No guest RAM writes, native result fabrication, or global pad pulse here.
};
class Bridge {
public:
    using SourceRam = ::at1::source_ui::SourceRamView;
    explicit Bridge(std::string_view computed_boot_elf_sha256 = {});
    void cancel(); // pending intent only; no native cancellation override
    void reset();
    bool begin_draw(SourceRam, Binding, std::uint64_t frame, Viewport);
    bool icon_enter(SourceRam, IconCall);
    bool matches_icon(SourceRam, unsigned stack, unsigned primitive) const;
    bool highlights(SourceRam, unsigned stack, unsigned primitive, int command) const;
    bool primitive_draw(SourceRam, const PrimitiveDraw &);
    bool label_draw(SourceRam, LabelDraw);
    bool body_enter(SourceRam, BodyEnter);
    bool body_draw(SourceRam, BodyDraw);
    bool finish_draw(SourceRam, Binding, Snapshot &out);
    // Hover and click both resolve the displayed target. Only a click arms the selector.
    Action activate(Event, const Snapshot &presented, Binding live,
                    SourceRam, Update, Environment);
    bool cancel_input(const SelectorState &, Binding, SourceRam, Update, Environment);
    bool cancel_pending() const { return pending_valid_ && pending_target_==-2; }
    bool wheel_input(const SelectorState &, Binding, SourceRam, Update, Environment, int direction);
    bool ring_wheel_input(Event, const Snapshot &, Binding, SourceRam, Update, Environment, int direction);
    std::uint32_t ring_navigation_read(SourceRam, Binding, Read, Environment, std::uint32_t original);
    bool wheel_pending() const { return pending_valid_ && (pending_target_==-3 || pending_target_==-4); }
    // One exact selector operand; cancel never calls a setter.
    // Confirmation is admitted only AFTER the original setter was executed.
    // Competing pressed/held input wins: the mouse intent is then discarded.
    std::uint32_t pressed_read(SourceRam, Binding live,
                               Read, Environment, std::uint32_t original);
private:
    bool supported_{}, drawing_{};
    Snapshot staged_{};
    SelectorState pending_{};
    std::uint32_t icon_stack_{}, update_stack_{}, body_actor_{}, body_stack_{}, sprite_stack_{};
    int icon_ordinal_{-1}, body_ordinal_{-1}, pending_target_{-1};
    bool pending_valid_{};
};
// Optional direct AOT seams; callbacks installed by parent EE coordinator.
// Null hooks preserve original CPU/register/budget behavior byte for byte.
enum class Seam { command_enter, command_ready, command_return, draw_begin,
                  draw_end, icon_enter, label_drawn, before_selector,
                  target_enter, target_return, target_ready, target_draw_begin,
                  target_draw_end, body_enter, body_renderer,
                  before_target_selector, actor_reset, before_ring_navigation };
struct Hooks {
    void (*observe)(Cpu &, Seam){};
    std::uint32_t (*pressed)(Cpu &, std::uint32_t){};
    // Parent kernel adapter; null is a mutation-free refusal, never synthetic focus.
    bool (*target_focus)(Cpu &, std::uint32_t, std::uint32_t, int){};
    std::uint32_t (*cancelled)(Cpu &, std::uint32_t){};
    std::uint32_t (*navigation)(Cpu &, std::uint32_t, bool down){};
    std::uint32_t (*ring_navigation)(Cpu &, std::uint32_t, std::uint32_t pc){};
    void (*body_drawn)(const BodyDraw &){};
    void (*primitive_drawn)(const PrimitiveDraw &){};
    bool (*highlight_icon)(unsigned stack,unsigned primitive){};
};
// Installed with the other EE callbacks before the runtime starts.
inline void (*body_draw_observer)(const BodyDraw &){};
inline void (*primitive_draw_observer)(const PrimitiveDraw &){};
inline bool (*highlight_icon)(unsigned stack,unsigned primitive){};
inline void observe_primitive_draw(const PrimitiveDraw &draw) {
    if(primitive_draw_observer)primitive_draw_observer(draw);
}
inline void observe_body_draw(const BodyDraw &draw) {
    if (body_draw_observer) body_draw_observer(draw);
}
std::uint32_t scoped_ring_read(Cpu &,std::uint32_t original,std::uint32_t pc);
void set_hooks(Hooks);
void notify(Cpu &, Seam);
bool focus_target(Cpu &, std::uint32_t continuation, std::uint32_t target, int id);
std::uint32_t scoped_read(Cpu &, std::uint32_t original);
std::uint32_t scoped_cancel_read(Cpu &, std::uint32_t original);
std::uint32_t scoped_navigation_read(Cpu &, std::uint32_t original, bool down);
} // namespace ps2::at1_battle_pointer
namespace ps2::kernel {
// Focus the encounter's target plan at the authenticated stage-6 input seam.
bool set_battle_target_pointer_focus(Cpu &, std::uint32_t continuation,
                                     std::uint32_t target, int target_id);
}
