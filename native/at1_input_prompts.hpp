#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <memory>
#include <utility>
#include <atomic>
#include <string_view>
#include <cstdint>
#include <string>
#include <span>

namespace at1::native_ui { struct CaptionRaster; }
namespace ps2::at1_input_prompts {
enum class Device : std::uint8_t { keyboard_mouse, xbox, playstation, nintendo_labels, nintendo_position, unknown_pad };
enum class Mark : std::uint8_t {
    none, keycap, letter, cross, circle,
    enter, space, backspace, tab, shift,
    mouse_left, mouse_middle, mouse_right, mouse_x1, mouse_x2, wheel_up, wheel_down
};
struct Label { Mark mark{}; std::string text; bool operator==(const Label &) const = default; };
// IM00..IM03: Circle, Cross, Square, Triangle in the game's action order.
using Bindings = std::array<Label, 4>;
struct Snapshot {
    std::uint64_t revision{};
    Device device{Device::keyboard_mouse};
    Bindings keyboard;
};
// Window owner publishes actual keys.ini bindings; no guessed keyboard defaults.
void publish_bindings(const Bindings &);
// Only the title consumer uses this compact keyboard legend. Publish the exact
// currently usable binding without allocating on the host-to-EE boundary.
inline std::atomic<std::uint64_t> title_keyboard{};
inline std::atomic<Device> title_device{Device::keyboard_mouse};
// The item page counter is a separate, retained image draw, not an IM token.
// Only prepare new ink on binding changes; a queued draw owns its old pixels.
// The pinned Windows libc++ provides the shared_ptr atomic operations, but
// not the C++20 atomic<shared_ptr<T>> specialization. Keep the publication
// semantics identical to the native renderer's retained image leases.
namespace detail {
inline std::shared_ptr<const ::at1::native_ui::CaptionRaster> keyboard_page_ink;
}
inline auto load_keyboard_page_icon() {
    return std::atomic_load_explicit(&detail::keyboard_page_ink,std::memory_order_acquire);
}
inline void publish_keyboard_page_icon(std::shared_ptr<const ::at1::native_ui::CaptionRaster> ink) {
    std::atomic_store_explicit(&detail::keyboard_page_ink,std::move(ink),std::memory_order_release);
}
constexpr std::uint64_t title_key(std::string_view key) {
    if (key.size()>8) return 0;
    std::uint64_t packed=0;
    for (unsigned char ch:key) {
        if (!((ch>='A' && ch<='Z') || (ch>='0' && ch<='9') || ch==' ' || ch=='-' || ch=='+' || ch=='/'))
            return 0;
        packed=(packed<<8)|ch;
    }
    return packed;
}
void accepted_input(Device);
Snapshot snapshot();
Label label(const Snapshot &, unsigned im_id);
struct Counters { std::uint64_t layouts{}, replacements{}, refused{}, draws{}; };
Counters counters();
// Supplied only by the UI owner at begin. A nonempty original is an exact,
// authenticated static AT1UI01 row (never an external/dynamic text buffer).
// Bare pointers retain the existing producer-pinned source contract.
struct SourceIdentity {
    std::uint32_t pointer{};
    std::span<const std::uint8_t> original{};
    constexpr SourceIdentity(std::uint32_t p=0):pointer(p) {}
    constexpr SourceIdentity(std::uint32_t p,std::span<const std::uint8_t> b):pointer(p),original(b) {}
    constexpr operator std::uint32_t() const { return pointer; }
};
bool observe(Cpu &, std::uint32_t pc, SourceIdentity source_identity = {});
}

