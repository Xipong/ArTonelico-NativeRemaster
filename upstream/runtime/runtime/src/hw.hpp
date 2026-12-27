#pragma once

#include "ps2/cpu.hpp"
#include "ps2/ee_interrupts.hpp"

#include <cstdint>
#include <functional>

namespace ps2::state {
class Stream;
}

namespace ps2 {

extern std::uint8_t g_vu0_code[4096];
extern std::uint8_t g_vu0_mem[4096];

std::uint32_t physical(std::uint32_t a);

namespace hw {

void state(ps2::state::Stream &s);
std::function<void()> event_action(int id, std::uint64_t at);

enum Event {
    kEventVblank,
    kEventVblankEnd,
    kEventTimer0,
    kEventTimer1,
    kEventTimer2,
    kEventTimer3,
    kEventDma0,
    kEventIop = kEventDma0 + 10,
    kEventCount,
    // The IPU event has a distinct scheduler identity.
    kEventIpuDecode = -1
};

void vblank_start();
std::uint64_t graphics_interrupt_mask();
std::uint64_t graphics_status();
void set_graphics_interrupt_mask(std::uint64_t value);
void set_video_mode(std::uint32_t interlace, std::uint32_t mode, std::uint32_t field);
// The video mode of the last SetGsCrt call (0 when it was never called): 2 NTSC, 3 PAL, 0x50 480p, 0x51 1080i, 0x52 720p, VGA modes
// above. Safe to read from the window and render threads.
std::uint32_t crt_mode();

std::uint32_t read32(std::uint32_t a);
void write32(std::uint32_t a, std::uint32_t v);
std::uint64_t read64(std::uint32_t a);
void write64(std::uint32_t a, std::uint64_t v);
void read128(std::uint32_t a, Reg128 &out);
void write128(std::uint32_t a, const Reg128 &v);

void reset();

}

}
