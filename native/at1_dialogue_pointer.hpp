#pragma once
#include "at1_dialogue_scene.hpp"
#include "native_input_geometry.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace desktop_input { class PointerBridge; }
namespace ps2::at1_dialogue_pointer {
inline constexpr std::string_view retail_sha256 =
    "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
inline constexpr std::uint32_t base = 0xc3fb98, stride = 480;
// Native lifetime is observed at exact AOT birth/retire stores below. Parent
// supplies exclusive modal/presentation ownership, never a fabricated generation.
struct Context {
    std::uint32_t slot{};
    std::uint64_t generation{}, modal_epoch{}, viewport_revision{};
    bool owns_surface{};
    float x_scale=1.f; // Requested chart latched by the drawing source.
    bool operator==(const Context &) const = default;
};
struct Draw {
    std::uint32_t pc{}, record{}, descriptor{}, stack{};
    std::int32_t x{}, y{};
};
struct Rect {
    int left{}, top{}, right{}, bottom{}; // actual draw endpoints, HALF OPEN
    bool operator==(const Rect &) const = default;
};
struct Snapshot {
    Context context{};
    std::uint64_t frame{};
    Rect rect{};
    std::uint32_t text{};
    std::array<std::uint8_t, 64> identity{};
    std::uint64_t side_serial{};
};
// EE-thread owned. The existing host PointerBridge alone owns the input queue.
// Supports ONLY the settled style-0 main nine-patch body, with ordinary native
// name/tail records allowed but NOT added to the hit rectangle; single live slot.
class Bridge {
public:
    explicit Bridge(std::string_view boot_sha256 = {});
    void bind_boot(std::string_view actual_sha256);
    void attach(desktop_input::PointerBridge *transport);
    // Direct AOT observations: EFF8=real birth/reuse; E4C0=pool reset;
    // EB64/EC2C/EE40=free; F560/F5B8/F620/F668=actual close store.
    // EE-only, register/RAM read-only. Unsupported site is a no-op.
    bool native_lifetime(std::span<const std::uint8_t> ram, std::uint32_t pc,
                         std::uint32_t slot = 0);
    std::uint64_t native_generation(std::uint32_t slot) const;
    void set_context(Context context); // refresh before draw AND consumer
    void begin_frame(std::uint64_t frame);
    bool before_draw(std::span<const std::uint8_t> ram, Draw draw);
    bool after_draw(std::span<const std::uint8_t> ram, std::uint32_t pc);
    // EE copies completed() into parent's submitted-frame mailbox. On actual
    // render ACK, EE returns that EXACT old snapshot, not the newest draw.
    const Snapshot *completed() const { return pending_valid_ ? &pending_ : nullptr; }
    bool publish_presented(std::span<const std::uint8_t> ram,
                           const Snapshot &submitted, std::uint64_t frame,desktop_input::GeometryReceipt geometry);
    // Replace ONLY the original 0x13ebcc read; never write the global input word.
    // Wrong PC/address/slot/state is an identity operation on original_word.
    std::uint32_t pressed_read(std::span<const std::uint8_t> ram,
                              std::uint32_t pc, std::uint32_t address,
                              std::uint32_t consumer_slot, std::uint64_t host_frame,
                              std::uint32_t original_word);
    void revoke_presented(); // retire input proof without erasing the next draw
    void deactivate(); // call BEFORE another modal publisher acquires transport
    const Snapshot *presented() const { return presented_valid_ ? &presented_ : nullptr; }
    // Exact direct AOT seams; templates use the REAL runtime Cpu register layout.
    template<class Cpu> void before_draw(Cpu &c, std::span<const std::uint8_t> ram) {
        before_draw(ram, {0x1401e0, c.r[17].w[0], c.r[15].w[0], c.r[29].w[0],
                         static_cast<std::int32_t>(c.r[6].w[0]), static_cast<std::int32_t>(c.r[7].w[0])});
    }
    template<class Cpu> void after_draw(Cpu &c, std::span<const std::uint8_t> ram) {
        after_draw(ram, 0x1401ec);
        ::at1::dialogue_scene::finish_chrome(c.r[29].w[0],c.r[17].w[0]-16,c.r[22].w[0]);
    }
    template<class Cpu> void finish_balloon(Cpu &c, std::uint32_t pc) {
        ::at1::dialogue_scene::leave(c.r[29].w[0],c.r[16].w[0],c.r[17].w[0],pc==0x13e8c0);
    }
    template<class Cpu> std::uint32_t pressed_read(Cpu &c, std::span<const std::uint8_t> ram,
                                                  std::uint32_t word) {
        return pressed_read(ram, 0x13ebcc, c.r[15].w[0] - 5584u,
                            c.r[4].w[0], frame_, word);
    }
private:
    bool commit_presented(const Snapshot &snapshot,desktop_input::GeometryReceipt geometry);
    desktop_input::GeometryReceipt geometry_;
    bool supported_{};
    desktop_input::PointerBridge *transport_{};
    Context context_{};
    std::uint64_t frame_{}, epoch_{}, last_injected_frame_{}, last_presented_frame_{}, next_generation_{};
    std::array<std::uint64_t, 5> generations_{};
    bool injected_{}, staged_valid_{}, pending_valid_{}, presented_valid_{};
    Snapshot staged_{}, pending_{}, presented_{};
};
// Cold-boot parent calls bind_boot(actual hash), attach(existing transport), and
// lifecycle/presentation methods. No runtime/SDL registration happens implicitly.
Bridge &session();
} // namespace ps2::at1_dialogue_pointer
