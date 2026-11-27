#pragma once
#include "ps2/cpu.hpp"
#include <array>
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
void accepted_input(Device);
Snapshot snapshot();
Label label(const Snapshot &, unsigned im_id);
struct Counters { std::uint64_t layouts{}, replacements{}, refused{}, flushes{}, staged_draws{}; };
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

