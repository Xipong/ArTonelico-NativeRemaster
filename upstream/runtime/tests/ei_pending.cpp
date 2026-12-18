// Adapted from exoteric33/ps2-native-recomp 82b8f2f8.
// MIT Copyright (c) 2026 Samir Nuri, exoteric33; see ../LICENSE.
// No game data: an interrupt that is pending when the program turns interrupts back on is taken at once, as on the console, not at
// the next preemption point some instructions later. Issue 100 (GTA Vice City, black screen after the opening films): the
// game's DMA queue kick calls EnableDmac(1) inside DI ... EI while channel 1's status bit is still set from a transfer that ended under
// the mask; on the console the handler runs at the EI, here it ran only later, after the kick had read the state the handler changes,
// and the kick then started an empty queue slot that never finished. The handler here is kHandlerReturn (it returns at once), so
// "taken" shows as the channel's status bit being cleared (the kernel acknowledges the channel before it runs the handlers).
#include "hw.hpp"
#include "kernel.hpp"
#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/system.hpp"

#include <cstdio>
#include <initializer_list>

namespace {
namespace hw = ps2::hw;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

constexpr std::uint32_t kEie = 0x10000u, kIe = 0x1u;
constexpr std::uint32_t kCaller = 0x00100000u;  // where the "system call" instruction is said to be

void syscall_with(std::uint32_t n, std::uint32_t a0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0) {
    ps2::Cpu &c = ps2::g_cpu;
    c.r[3].sd[0] = n;
    c.r[4].sd[0] = a0;
    c.r[5].sd[0] = a1;
    c.r[6].sd[0] = a2;
    c.r[7].sd[0] = a3;
    c.pc = kCaller + 4;
    ps2::syscall(c, kCaller);
}

bool channel_pending(unsigned ch) { return (hw::dmac_pending() >> ch) & 1u; }

void release_wait_thread() {
    namespace kernel = ps2::kernel;
    auto &c = ps2::g_cpu;
    kernel::start_main_thread(kCaller, 0, 0, 0);
    const int caller = kernel::current_thread();
    syscall_with(0x29, 0, 32); // ChangeThreadPriority(self)
    constexpr auto sema = 0x120000u, worker = sema + 64, status = worker + 64;
    ps2::fill_ram(sema, 0, 192);
    ps2::st32(sema + 4, 1); // max 1, initially empty
    syscall_with(0x40, sema);
    const auto sid = c.r[2].w[0];
    ps2::st32(worker + 4, kCaller + 0x100);
    ps2::st32(worker + 8, 0x130000);
    ps2::st32(worker + 12, 0x2000);
    ps2::st32(worker + 20, 8);
    syscall_with(0x20, worker);
    const int tid = c.r[2].sw[0];
    syscall_with(0x22, tid);
    check(tid > 0 && kernel::current_thread() == tid, "higher priority worker preempts its creator");
    c.r[16].d[1] = 0x1111;
    syscall_with(0x44, sid); // WaitSema
    check(kernel::current_thread() == caller, "empty semaphore blocks the worker");
    syscall_with(0x47, sid, status);
    check(ps2::ld32(status + 12) == 1, "one semaphore waiter before ReleaseWaitThread");

    c.r[16].d[1] = 0x2222;
    c.r[2].sd[0] = -999; // must be replaced in the caller's saved context
    syscall_with(0x2D, tid);
    check(kernel::current_thread() == tid && c.r[16].d[1] == 0x1111 && c.r[2].sd[0] == -418,
          "worker resumes with interrupted WaitSema result");
    syscall_with(0x32, 0); // SleepThread returns control to the caller
    check(kernel::current_thread() == caller && c.r[16].d[1] == 0x2222 && c.r[2].sd[0] == tid &&
          c.pc == ((kCaller + 4) | ps2::kUnwind), "caller recovers its ReleaseWaitThread result and continuation");
    syscall_with(0x47, sid, status);
    check(ps2::ld32(status + 12) == 0, "released worker has left the semaphore queue");
    syscall_with(0x42, sid);
    syscall_with(0x45, sid);
    check(c.r[2].w[0] == sid, "next signal remains available to PollSema");
    syscall_with(0x45, sid);
    check(c.r[2].sd[0] == -1, "one signal supplies exactly one permit");
}

void reuse_pending_alarm() {
    auto &c = ps2::g_cpu;
    syscall_with(0x18, 1, ps2::kHandlerReturn);
    const auto id = c.r[2].w[0];
    ps2::kernel::alarm_action(id)(); // due, but service has not run the callback
    syscall_with(0x19, id);
    syscall_with(0x18, 100, ps2::kHandlerReturn);
    check(c.r[2].w[0] == id, "cancelled alarm slot is reused");
    ps2::kernel::service(c);
    syscall_with(0x18, 100, ps2::kHandlerReturn);
    check(c.r[2].w[0] != id, "stale pending delivery did not consume the replacement alarm");
}

}  // namespace

int main() {
    ps2::Cpu &c = ps2::g_cpu;
    hw::reset();
    c.cop0[12] = kEie | kIe;
    syscall_with(0x12, 1, ps2::kHandlerReturn, 0, 0);  // AddDmacHandler(1, handler, 0, 0)
    syscall_with(0x12, 2, ps2::kHandlerReturn, 0, 0);  // AddDmacHandler(2, handler, 0, 0)

    // 1. EI with a pending, unmasked channel: the handler runs inside set_interrupts
    c.cop0[12] = kIe;                 // DI
    hw::dmac_raise(1);                // the transfer ended while the channel was masked: CIS1 set
    hw::dmac_set_mask(1, true);       // EnableDmac(1), still under DI
    check(channel_pending(1), "channel 1 is pending under DI");
    ps2::set_interrupts(c, true);     // EI
    check(!channel_pending(1), "EI takes the pending channel 1 interrupt at once");

    // 2. EI with nothing pending changes nothing; DI then EI with the channel masked does not run it
    ps2::set_interrupts(c, false);
    hw::dmac_set_mask(1, false);
    hw::dmac_raise(1);
    ps2::set_interrupts(c, true);
    check(!channel_pending(1), "a masked channel is not pending");
    hw::dmac_set_mask(1, true);       // unmasked outside the kernel's view with interrupts on: taken at the next safe point, not here
    check(channel_pending(1), "unmasking alone does not run the handler");
    ps2::kernel::service(c);
    check(!channel_pending(1), "the next safe point takes it");

    // 3. MTC0 to Status that sets EIE takes it too
    ps2::set_interrupts(c, false);
    hw::dmac_raise(1);
    ps2::mtc0(c, 12, kEie | kIe);
    check(!channel_pending(1), "MTC0 Status with EIE takes the pending interrupt");

    // 4. a system call that leaves an interrupt pending and enabled returns with the unwind bit, so the caller's next
    //    instruction runs after the handler (ERET on the console)
    hw::dmac_set_mask(2, false);
    hw::dmac_raise(2);
    syscall_with(0x16, 2);            // EnableDmac(2) with interrupts on
    check((c.pc & ps2::kUnwind) != 0, "EnableDmac with the channel's status bit set returns through the dispatcher");
    check((c.pc & ~ps2::kUnwind) == kCaller + 4, "and goes on after the system call");
    c.pc &= ~ps2::kUnwind;
    ps2::kernel::service(c);
    check(!channel_pending(2), "where the handler runs");
    syscall_with(0x16, 2);
    check((c.pc & ps2::kUnwind) == 0, "with nothing pending a system call returns as before");

    // Local negative controls: EIE alone does not bypass IE/EXL/ERL.
    for (const auto status : {0u, kIe | 2u, kIe | 4u}) {
        c.cop0[12] = status;
        hw::dmac_raise(1);
        ps2::set_interrupts(c, true);
        check(channel_pending(1), "EI respects IE, EXL and ERL masks");
        ps2::mtc0(c, 12, kEie | kIe);
        check(!channel_pending(1), "MTC0 clearing exception masks drains the pending channel");
    }
    c.cop0[12] = kIe;
    hw::dmac_raise(1);
    ps2::mtc0(c, 9, kEie | kIe);
    check(channel_pending(1) && c.cop0[12] == kIe, "writing another COP0 register cannot enable delivery");
    hw::dmac_raise(2);
    hw::intc_set_mask(2, true);
    hw::intc_raise(2);
    c.pc = kCaller + 4;
    c.r[5].d[0] = 0x123456789ABCDEF0ull;
    c.r[5].d[1] = 0xFEDCBA9876543210ull;
    ps2::set_interrupts(c, true);
    check(!channel_pending(1) && !channel_pending(2) && !hw::intc_pending(),
          "one EI drains simultaneous DMAC and INTC pending causes");
    check(c.pc == kCaller + 4 && c.r[5].d[0] == 0x123456789ABCDEF0ull &&
          c.r[5].d[1] == 0xFEDCBA9876543210ull && c.cop0[12] == (kEie | kIe),
          "nested sentinel handlers restore caller PC, full-width register and status");

    release_wait_thread();
    reuse_pending_alarm();
    std::printf("ei pending: %d failed\n", failed);
    return failed ? 1 : 0;
}
