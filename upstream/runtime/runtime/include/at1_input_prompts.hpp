#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <string>

namespace ps2::at1_input_prompts {
// Direct canvas submission bypasses the original flush/bank lifecycle. Keep
// only the source-bound REGLIST producer until the actual GIF owner admits it.
inline constexpr bool direct_contract_verified = false;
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
struct Counters { std::uint64_t layouts{}, replacements{}, refused{}, flushes{}, native_draws{}; };
Counters counters();
// EE owner. UI source_identity is supplied ONLY at begin; all other calls use 0.
// Known source 00a368e0 is the actual help/settings bottom-row prompt. Native
// IM04 selection and every unknown icon/control remain the original consumer.
bool observe(Cpu &, std::uint32_t pc, std::uint32_t source_identity = 0);
}

