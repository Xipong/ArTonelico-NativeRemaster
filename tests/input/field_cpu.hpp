#pragma once

#include "ps2/generated.hpp"
#include "../fixtures/ee_ram_only.hpp"
#include "../fixtures/retail_ee_image.hpp"

namespace ps2 {
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char*) { throw std::runtime_error("unexpected watch"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption in fixture"); }
void breakpoint(Cpu&, std::uint32_t) { throw std::runtime_error("unexpected retail breakpoint"); }
std::uint32_t cfc2(Cpu& c, std::uint32_t reg) {
    if (reg != 22) throw std::runtime_error("unexpected VU0 control read");
    return c.vu0.q;
}
void ctc2(Cpu& c, std::uint32_t reg, std::uint32_t value) {
    if (reg != 22) throw std::runtime_error("unexpected VU0 control write");
    c.vu0.q = value;
}
}
