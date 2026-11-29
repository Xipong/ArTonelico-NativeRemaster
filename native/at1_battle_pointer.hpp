#pragma once
#include "at1_pointer.hpp"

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
// Live retail publishes 0xffff0000 with every pad button released. Zero
// also occurs before input initialization. Other values retain priority.
constexpr bool pad_activity(std::uint32_t pressed, std::uint32_t held) {
    return pressed || (held && held != 0xffff0000u);
}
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
};
struct Point { double x{}, y{}; bool operator==(const Point &) const = default; };
struct Quad { std::array<Point,4> strip{}; bool valid{}; bool operator==(const Quad &) const = default; };
struct Target { int id{-1}; std::uint32_t actor{}; bool operator==(const Target &) const = default; };
struct Body { int ordinal{-1}; Quad quad{}; bool operator==(const Body &) const = default; };
struct Snapshot {
    Binding binding{};
    Viewport viewport{};
    std::uint64_t frame{};
    int count{}, selected{}, turn_id{-1}, origin_x{}, origin_y{};
    std::uint32_t phase{};
    std::array<int,10> ids{};
    std::array<std::uint32_t,10> sources{};
    std::array<std::uint8_t,10> flags{};
    std::array<Quad,10> icons{}; // authored projected XYZ per native ring ordinal
    Rect label{};
    bool label_valid{};
    // Native single-enemy Attack list, in T+4 order (NOT visible actor-slot order).
    std::array<Target,8> targets{};
    std::array<int,8> horizontal_ids{};
    int target_kind{-1}, horizontal_selected{}, body_count{};
    std::array<Body,128> bodies{}; // accepted source body quads in draw order

};
// The publisher keeps immutable ACKed geometry during ordinary icon pulses.
bool same_identity_surface(const Snapshot &, const Snapshot &);
struct IconCall { std::uint32_t pc{}, ring{}, item{}, stack{}, return_pc{}; }; // PRE 2ba288
struct PrimitiveDraw {
    std::uint32_t pc{}, stack{}, primitive{}, return_pc{}, vertex{}, packet_xyz{};
}; // completed 1120b8 return at 12d134, or final colored packet vertex at 12d08c
struct LabelDraw { std::uint32_t pc{}, ring{}, stack{}, return_pc{}, list{}; }; // PRE 2ba510
struct BodyEnter { std::uint32_t pc{}, actor{}, stack{}; }; // 1d573c / 1db800
struct BodyDraw { std::uint32_t stack{}, sprite{}, part{}; }; // 128728
// Read-only emitted sprite storage for packet diagnostics.
std::span<const std::uint8_t> sprite_packet_memory(std::span<const std::uint8_t> ram,
    std::span<const std::uint8_t> scratch, std::uint32_t address, unsigned bytes);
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
    explicit Bridge(std::string_view computed_boot_elf_sha256 = {});
    void cancel(); // pending intent only; no native cancellation override
    void reset();
    bool begin_draw(std::span<const std::uint8_t>, Binding, std::uint64_t frame, Viewport);
    bool icon_enter(std::span<const std::uint8_t>, IconCall);
    bool primitive_draw(std::span<const std::uint8_t>, PrimitiveDraw,
                        std::span<const std::uint8_t> scratch = {});
    bool label_draw(std::span<const std::uint8_t>, LabelDraw);
    bool body_enter(std::span<const std::uint8_t>, BodyEnter);
    bool body_projected(std::span<const std::uint8_t>, const Cpu &);
    bool body_draw(std::span<const std::uint8_t>, BodyDraw);
    bool finish_draw(std::span<const std::uint8_t>, Binding, Snapshot &out);
    // One host activation on button-down, bound to the image it actually hit.
    Action activate(Event, const Snapshot &presented, Binding live,
                    std::span<const std::uint8_t>, Update, Environment);
    bool cancel_input(const Snapshot &, Binding, std::span<const std::uint8_t>, Update, Environment);
    bool cancel_pending() const { return pending_valid_ && pending_target_==-2; }
    bool wheel_input(const Snapshot &, Binding, std::span<const std::uint8_t>, Update, Environment, int direction);
    bool ring_wheel_input(Event, const Snapshot &, Binding, std::span<const std::uint8_t>, Update, Environment, int direction);
    std::uint32_t ring_navigation_read(std::span<const std::uint8_t>, Binding, Read, Environment, std::uint32_t original);
    bool wheel_pending() const { return pending_valid_ && (pending_target_==-3 || pending_target_==-4); }
    // One exact selector operand; cancel never calls a setter.
    // Confirmation is admitted only AFTER the original setter was executed.
    // Competing pressed/held input wins: the mouse intent is then discarded.
    std::uint32_t pressed_read(std::span<const std::uint8_t>, Binding live,
                               Read, Environment, std::uint32_t original);
private:
    bool supported_{}, drawing_{};
    Snapshot staged_{}, pending_{};
    std::uint32_t icon_stack_{}, update_stack_{}, body_actor_{}, body_stack_{}, sprite_stack_{};
    struct BodyProjection {
        BodyDraw source;
        Quad quad;
    } body_;
    int icon_ordinal_{-1}, pending_target_{-1};
    bool pending_valid_{};
};
// Optional direct AOT seams; callbacks installed by parent EE coordinator.
// Null hooks preserve original CPU/register/budget behavior byte for byte.
enum class Seam { command_enter, command_ready, command_return, draw_begin,
                  draw_end, icon_enter, primitive_drawn, label_drawn, before_selector,
                  target_enter, target_return, target_ready, target_draw_begin,
                  target_draw_end, body_enter, body_renderer, body_drawn,
                  before_target_selector, actor_reset, before_ring_navigation,
                  hse_reserve_a, hse_reserve_b, hse_thunk_return, colored_primitive };
struct Hooks {
    void (*observe)(Cpu &, Seam){};
    std::uint32_t (*pressed)(Cpu &, std::uint32_t){};
    // Parent kernel adapter; null is a mutation-free refusal, never synthetic focus.
    bool (*target_focus)(Cpu &, std::uint32_t, std::uint32_t, int){};
    std::uint32_t (*cancelled)(Cpu &, std::uint32_t){};
    std::uint32_t (*navigation)(Cpu &, std::uint32_t, bool down){};
    std::uint32_t (*ring_navigation)(Cpu &, std::uint32_t, std::uint32_t pc){};
    void (*body_projected)(const Cpu &){};
};
// Installed with the other EE callbacks before the runtime starts.
inline void (*body_projection_observer)(const Cpu &){};
inline void observe_body_projection(const Cpu &cpu) {
    if (body_projection_observer) body_projection_observer(cpu);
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
// Parent kernel owner: checked original 1e268c(T,id), unit_0038 entry319.
// PRE 1e2704 only. Preserve complete Cpu except charged budget; NEVER refill.
// The original leaf is <= 246 budget units for 8+8 entries, no stack or calls.
inline constexpr int battle_target_pointer_setter_budget = 256;
bool set_battle_target_pointer_focus(Cpu &, std::uint32_t continuation,
                                     std::uint32_t target, int target_id);
}
