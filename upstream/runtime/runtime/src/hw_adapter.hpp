#pragma once
#include "at1_game_cadence.hpp"
#include "graphics_sync.hpp"
#include "render/renderer.hpp"
#include "vu_micro.hpp"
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
[[noreturn]] inline void reject_image_read() {
    throw std::logic_error("unowned graphics FIFO read reached native runtime");
}
inline void read_image(std::uint8_t *, std::uint32_t) { reject_image_read(); }
inline void write_fifo(const std::uint8_t *) {
    graphics_sync::retired_transfer(graphics_sync::Port::fifo, 1);
}
inline std::function<void()> graphics_event() {
    throw std::runtime_error("Checkpoint requires a graphics FINISH event without a packet device");
}

inline void read_dma_image(auto) { reject_image_read(); }
inline void send_gif(std::uint32_t qwc, auto) {
    graphics_sync::retired_transfer(graphics_sync::Port::dma, qwc);
}
inline void vif1_idle() {}
}
