#pragma once
#include "pcsx2gs_api.h"
#include <cstdint>

namespace ps2::gs::external {
bool selected();
void validate();
void open(void *hwnd, std::uint32_t width, std::uint32_t height, int scale, bool widescreen);
void close();
void resize(std::uint32_t width, std::uint32_t height);
void reset(bool clear_vram);
void gif_soft_reset(std::uint32_t mask);
void gif(int path, const std::uint8_t *data, std::uint32_t qwc);
void read_fifo(std::uint8_t *data, std::uint32_t qwc);
void present(const Pcsx2GsPrivRegs &regs);
// Primitive assembly statistics only, no second GS register/VRAM/rasterizer mirror.
void note_write(std::uint32_t reg, std::uint64_t value);
std::uint64_t primitives();
void stats();
}
