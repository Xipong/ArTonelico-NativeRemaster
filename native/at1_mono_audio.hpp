#pragma once
#include <cstdint>

namespace ps2 {
struct Cpu;
namespace state { class Stream; }
namespace at1_mono_audio {

bool start(Cpu &);
bool control(Cpu &);
bool volume(Cpu &);
// The two source entries surround the retail VBlank readiness poll.
inline constexpr std::uint32_t prefetch_entry = 0x148544, prefetch_resume = 0x1485bc;
inline constexpr std::uint32_t prefetch_vblank = 0x106c68;
bool poll_prefix(Cpu &, std::uint32_t pc);
template<class VBlank>
void prefetch(Cpu &cpu, std::uint32_t pc, VBlank wait) {
    while (poll_prefix(cpu, pc)) {
        if (!wait()) return;
        pc = prefetch_resume;
    }
}
void initialize();
void reset();
void heartbeat();
void source_state(state::Stream &);

}
}
