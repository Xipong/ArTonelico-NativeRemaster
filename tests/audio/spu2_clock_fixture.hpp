#pragma once

// Guest scheduler and PCM sink shared by standalone SPU2 mixer witnesses.
#include "iop/iop_hw.hpp"
#include "iop/kernel.hpp"
#include "iop/spu2.hpp"

#include <cstdlib>
#include <vector>

namespace fixture {
inline std::uint64_t clock{}, next{};
inline ps2::iop::kernel::JobHandler handler{};
inline std::vector<std::int16_t> pcm;

inline void advance(unsigned batches = 1) {
    while (batches--) {
        clock = next;
        handler(ps2::iop::kernel::Job{ps2::iop::kernel::kJobSpuTick});
    }
}

inline void reset() {
    clock = next = 0;
    pcm.clear();
    ps2::iop::spu2::reset();
    ps2::iop::spu2::set_sink([](const std::int16_t *samples, std::size_t frames) {
        pcm.insert(pcm.end(), samples, samples + frames * 2);
    });
}

inline void reg(unsigned offset, unsigned value) {
    ps2::iop::spu2::write(0x1f900000u + offset, value, 2);
}
}

namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16]{};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) { std::abort(); }
}
namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {}
void raise_interrupt(unsigned) {}
}
namespace ps2::iop::kernel {
std::uint64_t now() { return fixture::clock; }
void register_job(std::uint32_t kind, JobHandler handler) {
    if (kind == kJobSpuTick) fixture::handler = handler;
}
void schedule(std::uint64_t at, const Job &job) {
    if (job.kind == kJobSpuTick) fixture::next = at;
}
}
