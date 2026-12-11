#include "iop/kernel.hpp"
#include "iop/hw.hpp"
#include "kernel.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ctime>

// Real scheduler and interpreter with synthetic RAM and a timed DMA stub.
namespace ps2::iop {
std::uint32_t g_watch_hi{};
std::uint8_t read8(std::uint32_t) { std::abort(); }
std::uint16_t read16(std::uint32_t) { std::abort(); }
std::uint32_t read32(std::uint32_t) { std::abort(); }
void write8(std::uint32_t, std::uint8_t) { std::abort(); }
void write16(std::uint32_t, std::uint16_t) { std::abort(); }
void write32(std::uint32_t at, std::uint32_t) {
    if (at != 0x1f801000u) std::abort();
    kernel::schedule(kernel::now() + 65, kernel::Job{kernel::kJobDmaDone});
}
int hw::next_pending_interrupt() { return -1; }
void hw::acknowledge_interrupt(unsigned) {}
void hw::set_interrupt_mask(unsigned, bool) {}
}
namespace ps2::kernel {
void wake_game_audio(GameAudioEvent) {}
}

int main(int argc, char **) {
    using namespace ps2::iop;
    using namespace ps2::iop::kernel;
    constexpr unsigned entry = 0x2000;
    set_ram32(entry, 0x08000000u | (entry >> 2)); // j entry
    set_ram32(entry + 4, 0x26100001u);            // addiu s0,s0,1 in delay slot
    const auto original = create_thread(entry, 0x400, 8, 0, 0, 0);
    start_thread(original, 0);
    run(512 * kClockDivider);
    assert(g_cpu.r[16] == 256 && g_cpu.pc == entry);

    const unsigned cycles = argc > 1 ? 4u << 20 : 16384;
    for (bool request : {false, true}) {
        interrupt_state(true);
        if (request) reschedule();
        const auto start = now();
        const auto counter = g_cpu.r[16];
        const auto before = std::clock();
        run(cycles * kClockDivider);
        const auto elapsed = std::clock() - before;
        assert(now() == start + cycles && current()->id == original);
        assert(g_cpu.r[16] == counter + cycles / 2 && g_cpu.pc == entry);
        std::printf("switch=%d cycles=%u cpu_ms=%.3f counter=%u\n", request, cycles,
                    1000. * elapsed / CLOCKS_PER_SEC, g_cpu.r[16]);
        interrupt_state(false);
        run(2 * kClockDivider);
    }
    if (argc > 1) return 0;

    // The executing instruction itself can introduce an earlier deadline.
    // DMA still advances under the mask, without consuming a pending switch.
    static std::uint64_t dma_at;
    register_job(kJobDmaDone, [](const Job &) { dma_at = now(); });
    const auto issue = register_hle("fixture", 1, [](Cpu &) {
        schedule(now() + 32, Job{kJobDmaDone});
    });
    set_ram32(entry + 0x200, (kHleOpcode << 26) | issue);
    set_ram32(entry + 0x300, 0xad000000u); // sw zero,0(t0)
    set_ram32(entry + 0x304, 0x08000000u | (entry >> 2));
    for (bool masked : {true, false}) {
        for (bool store : {false, true}) {
            interrupt_state(masked);
            if (masked) reschedule();
            const auto start = now();
            dma_at = 0;
            g_cpu.pc = entry + (store ? 0x300 : 0x200);
            g_cpu.npc = g_cpu.pc + 4;
            g_cpu.r[31] = entry;
            g_cpu.r[8] = 0x1f801000u;
            run(513 * kClockDivider);
            assert(dma_at == start + (store ? 65 : 32));
            assert(current()->id == original && interrupts_suspended() == masked);
            interrupt_state(false);
            run(2 * kClockDivider);
        }
    }

    // Unmask inside a slice. A previously held completion must run at the
    // next instruction boundary, even when no thread switch was requested.
    const auto resume = register_hle("fixture", 0, [](Cpu &) { interrupt_state(false); });
    set_ram32(entry + 0x100, (kHleOpcode << 26) | resume);
    for (bool preempt : {false, true}) {
        interrupt_state(true);
        const auto start = now();
        std::uint64_t delivered = 0;
        schedule(start, [&] { delivered = now(); });
        const auto other = preempt ? create_thread(entry, 0x400, 4, 0, 0, 0) : 0;
        if (preempt) start_thread(other, 0);
        g_cpu.pc = entry + 0xf0; // four NOPs before CpuResumeIntr
        g_cpu.npc = g_cpu.pc + 4;
        g_cpu.r[31] = entry;
        run(37 * kClockDivider);
        assert(delivered == start + 5);
        assert(!interrupts_suspended() && current()->id == (preempt ? other : original));
        if (preempt) assert(g_cpu.r[16] == 16);
    }
}
