#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <atomic>
#include <string_view>
#include <cstdint>
#include <string>
#include <span>

namespace ps2::at1_input_prompts {
enum class Device : std::uint8_t { keyboard_mouse, xbox, playstation, nintendo_labels, nintendo_position, unknown_pad };
enum class Mark : std::uint8_t {
    none, keycap, letter, cross, circle,
    enter, space, backspace, tab, shift,
    mouse_left, mouse_middle, mouse_right, mouse_x1, mouse_x2, wheel_up, wheel_down
};
struct Label { Mark mark{}; std::string text; bool operator==(const Label &) const = default; };
struct Snapshot {
    std::uint64_t revision{};
    Device device{Device::keyboard_mouse};
    std::array<Label, 2> keyboard; // logical PS2 Circle/confirm, Cross/back
};
// Window owner publishes actual keys.ini bindings; no guessed keyboard defaults.
void publish_bindings(const std::array<Label, 2> &);
// Only the title consumer uses this compact keyboard legend. Publish the exact
// currently usable binding without allocating on the host-to-EE boundary.
inline std::atomic<std::uint64_t> title_keyboard{};
inline std::atomic<Device> title_device{Device::keyboard_mouse};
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

