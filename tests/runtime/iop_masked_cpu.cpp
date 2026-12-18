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
void hw::reset() {}
void hw::soft_reset() {}
void kernel::install_libraries() {}
void kernel::install_io() {}
void kernel::install_io_stubs() {}
void kernel::install_cdvd() {}
void kernel::install_sif() {}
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
    reset();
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

    // A module may resolve a missing import after its stub was installed.
    // Switching tracing or replacing the binding must preserve that stub ID.
    Cpu probe{};
    const auto import = kernel::def("fixture", 8, nullptr, nullptr);
    probe.r[2] = 123;
    call_hle(probe, import);
    assert(probe.r[2] == 0);
    set_trace(false, true);
    assert(kernel::def("fixture", 8, "answer", fixed_result<17>) == import);
    call_hle(probe, import);
    assert(probe.r[2] == 17);
    set_trace(false, false);
    assert(kernel::def("fixture", 8, "answer", fixed_result<23>) == import);
    call_hle(probe, import);
    assert(probe.r[2] == 23);

    // The executing instruction itself can introduce an earlier deadline.
    // DMA still advances under the mask, without consuming a pending switch.
    static std::uint64_t dma_at;
    register_job(kJobDmaDone, [](const Job &) { dma_at = now(); });
    const auto issue = kernel::def("fixture", 1, nullptr, [](Cpu &) {
        assert(ps2::iop::cycles() == now());
        schedule(now() + 32, Job{kJobDmaDone});
    });
    constexpr unsigned hle = entry + 0x200, store = entry + 0x400, nested = entry + 0x600;
    set_ram32(hle, (kHleOpcode << 26) | issue);
    set_ram32(store, 0xad000000u); // sw zero,0(t0)
    set_ram32(store + 4, 0x08000000u | (entry >> 2));
    // The nested callback runs three NOPs but owns no additional guest time.
    set_ram32(nested, (kHleOpcode << 26) | kernel::def("fixture", 2, nullptr, [](Cpu &) {
        call_guest(hle - 3 * 4);
    }));
    bool correct = true;
    struct Issue { unsigned pc, nops, delay; };
    for (bool masked : {true, false}) {
        for (auto [pc, nops, delay] : {Issue{hle, 0, 32}, Issue{store, 0, 65},
                                      Issue{hle, 100, 32}, Issue{store, 100, 65}, Issue{nested, 100, 32}}) {
            interrupt_state(masked);
            if (masked) reschedule();
            const auto start = now();
            dma_at = 0;
            g_cpu.pc = pc - 4 * nops;
            g_cpu.npc = g_cpu.pc + 4;
            g_cpu.r[31] = entry;
            g_cpu.r[8] = 0x1f801000u;
            run(513 * kClockDivider);
            if (dma_at != start + nops + delay) {
                std::fprintf(stderr, "pc=%x masked=%d expected DMA +%u, got +%llu\n",
                             pc, masked, nops + delay, static_cast<unsigned long long>(dma_at - start));
                correct = false;
            }
            assert(current()->id == original && interrupts_suspended() == masked);
            interrupt_state(false);
            run(2 * kClockDivider);
        }
    }

    // Unmask inside a slice. A previously held completion must run at the
    // next instruction boundary, even when no thread switch was requested.
    const auto resume = kernel::def("fixture", 0, nullptr, [](Cpu &) { interrupt_state(false); });
    set_ram32(entry + 0x100, (kHleOpcode << 26) | resume);
    for (bool preempt : {false, true}) {
        interrupt_state(true);
        const auto start = now();
        static std::uint64_t delivered;
        delivered = 0;
        register_job(kJobFsvComplete, [](const Job &) { delivered = now(); });
        schedule(start, Job{kJobFsvComplete});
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

    // A soft reboot retains the divider phase. A cold boot starts at phase zero.
    run(kClockDivider - 1);
    const auto at = now();
    soft_reset();
    run(1);
    assert(now() == at + 1);
    run(kClockDivider - 1);
    reset();
    run(1);
    if (now() != 0) {
        std::fprintf(stderr, "cold boot after 7 EE cycles: expected 0 IOP cycles, got %llu\n",
                     static_cast<unsigned long long>(now()));
        correct = false;
    }
    return correct ? 0 : 1;
}
