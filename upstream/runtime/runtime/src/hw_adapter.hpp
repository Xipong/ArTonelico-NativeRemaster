#pragma once
#include "at1_game_cadence.hpp"
#include "graphics_sync.hpp"
#include "render/renderer.hpp"
#include "vu_micro.hpp"
#include "ps2/state.hpp"
#include <stdexcept>

namespace ps2::hw::devices {
using graphics_sync::read;
using graphics_sync::write;
using graphics_sync::read_privileged;

inline void reset_graphics() { renderer::reset(); graphics_sync::reset(); }
inline void reset_vu() { vu::code_changed(); }
inline void vblank() { graphics_sync::vblank(); renderer::vblank(); }
inline void acknowledge_vblank() { at1_game_cadence::acknowledge(); }
inline void write_privileged(std::uint32_t address, std::uint64_t value) {
    if (graphics_sync::write_privileged(address, value)) renderer::reset_source_surfaces();
}
inline void read_image(std::uint8_t *) {
    throw std::logic_error("unowned graphics FIFO read reached native runtime");
}
inline void write_fifo(const std::uint8_t *) {
    graphics_sync::retired_transfer(graphics_sync::Port::fifo, 1);
}
inline std::function<void()> graphics_event(int) { return {}; }

inline void save_registers(state::Stream &s, auto &regs, InterruptRegisters &interrupts) {
    // The native checkpoint stores pending interrupts only.
    s.map(regs);
    if (s.loading()) interrupts.intc_latched = interrupts.intc_stat;
}
}
