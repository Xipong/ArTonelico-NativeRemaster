#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <memory>
#include <mutex>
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
// Some supported standard libraries lack atomic<shared_ptr<T>>. Lock only
// while exchanging the immutable lease, never while building or drawing it.
namespace detail {
inline std::mutex keyboard_page_ink_lock;
inline std::shared_ptr<const ::at1::native_ui::CaptionRaster> keyboard_page_ink;
}
inline auto load_keyboard_page_icon() {
    std::lock_guard guard(detail::keyboard_page_ink_lock);
    return detail::keyboard_page_ink;
}
inline void publish_keyboard_page_icon(std::shared_ptr<const ::at1::native_ui::CaptionRaster> ink) {
    std::lock_guard guard(detail::keyboard_page_ink_lock);
    detail::keyboard_page_ink.swap(ink);
}
// The native footer paints this compact alphabet, in one or two lines.
// Share the admission rule with the desktop label producer: never publish a
// keyboard legend that would fall back to an unrelated console icon.
constexpr std::string_view keycap_alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+./ *=[]\\#;'`,:";
constexpr bool keycap_text(std::string_view key) {
    return !key.empty() && key.size()<=7 &&
        key.find_first_not_of(keycap_alphabet)==key.npos;
}
constexpr std::uint64_t title_key(std::string_view key) {
    if (key.size()>8 || key.find_first_not_of(keycap_alphabet)!=key.npos) return 0;
    std::uint64_t packed=0;
    for (unsigned char ch:key) {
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

