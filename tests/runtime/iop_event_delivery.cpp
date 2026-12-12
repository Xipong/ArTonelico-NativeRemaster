#include "iop/kernel.hpp"
#include "iop/hw.hpp"
#include "kernel.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <vector>

// The scheduler runs its normal EE-to-IOP conversion and slice boundaries.
// The executing guest consumes its budget; the test drives interrupt masking.
namespace ps2::iop {
Cpu g_cpu{};
std::uint8_t g_ram[kRamSize];
void execute(Cpu &, std::int64_t &budget) { budget = 0; }
int hw::next_pending_interrupt() { return -1; }
void hw::acknowledge_interrupt(unsigned) {}
void hw::set_interrupt_mask(unsigned, bool) {}
}
namespace ps2::kernel {
void wake_game_audio(GameAudioEvent) {}
}

namespace {
using namespace ps2::iop;
using namespace ps2::iop::kernel;
using Clock = std::chrono::steady_clock;
std::vector<unsigned> events;
void mark(const Job &job) {
    events.push_back(job.a);
    if (job.b) schedule(now(), Job{kJobDmaDone, job.b});
}
void advance(unsigned cycles) { run(cycles * kClockDivider); }

void checkpoint() {
    const auto at = now();
    interrupt_state(true);
    schedule(at, Job{kJobFsvComplete, 1});
    schedule(at, Job{kJobSpuTick, 2});
    schedule(at + 2, Job{kJobFsvComplete, 3});
    schedule(at + 2, Job{kJobDmaDone, 4});
    advance(1);
    assert((events == std::vector<unsigned>{2}));
    ps2::state::Writer saved;
    ps2::iop::kernel::state(saved);
    for (unsigned run = 0; run < 2; ++run) {
        if (run) {
            ps2::state::Reader reader(saved.out.data(), saved.out.size());
            ps2::iop::kernel::state(reader);
            assert(interrupts_suspended() && now() == at + 1);
        }
        events.clear();
        advance(1);
        advance(1);
        assert((events == std::vector<unsigned>{4}));
        interrupt_state(false);
        advance(1);
        assert((events == std::vector<unsigned>{4, 1, 3}));
    }
}

void alarm_reuse() {
    events.clear();
    register_job(kJobAlarm, mark);
    const auto at = now() + 1;
    schedule(at, Job{kJobAlarm, 10});
    schedule(at, Job{kJobAlarm, 11});
    schedule(at, Job{kJobAlarm, 10});
    cancel_alarms(10, 0);
    schedule(at, Job{kJobAlarm, 10});
    ps2::state::Writer saved;
    ps2::iop::kernel::state(saved);
    cancel_alarms(11, 0);
    ps2::state::Reader restore(saved.out.data(), saved.out.size());
    ps2::iop::kernel::state(restore);
    restore.require_end();
    advance(2);
    assert((events == std::vector<unsigned>{11, 10}));
}

void running_thread_lifetime() {
    const auto original = current()->id;
    ps2::state::Writer saved;
    ps2::iop::kernel::state(saved);
    const auto other = create_thread(0x2000, 0x400, 4, 0, 0, 0);
    start_thread(other, 0);
    advance(1);
    assert(current() == thread(other) && !delete_thread(other));
    fault("fixture releases the running thread");
    assert(!current() && delete_thread(other));
    advance(1);
    assert(current() == thread(original));
    ps2::state::Reader restore(saved.out.data(), saved.out.size());
    ps2::iop::kernel::state(restore);
    assert(current() == thread(original) && current()->id == original);
}

void masked_deadlines() {
    // An overdue software completion cannot hide the next hardware deadline.
    const auto at = now();
    events.clear();
    interrupt_state(true);
    schedule(at, Job{kJobFsvComplete, 1});
    schedule(at + 17, Job{kJobDmaDone, 2});
    schedule(at + 33, Job{kJobSpuTick, 3});
    advance(18);
    assert((events == std::vector<unsigned>{2}));
    advance(16);
    assert((events == std::vector<unsigned>{2, 3}));
    interrupt_state(false);
    advance(1);
    assert((events == std::vector<unsigned>{2, 3, 1}));
    events.clear();

    // Changing the mask in the first callback also holds its due sibling.
    register_job(kJobAlarm, [](const Job &) { interrupt_state(true); });
    schedule(now(), Job{kJobAlarm});
    schedule(now(), Job{kJobFsvComplete, 4});
    schedule(now(), Job{kJobDmaDone, 5});
    advance(1);
    assert((events == std::vector<unsigned>{5}));
    interrupt_state(false);
    advance(1);
    assert((events == std::vector<unsigned>{5, 4}));
    events.clear();
}

void immediate_wakeup() {
    // A due completion may wake the blocking thread before the first
    // scheduler switch. Its result belongs to the resumed CPU context.
    auto *waiting = current();
    g_cpu.r[2] = 0;
    block(g_cpu, kWaitSema, 7);
    constexpr auto deleted = static_cast<std::uint32_t>(-425);
    register_job(kJobDelayWake, [](const Job &job) { wake(*thread(job.a), job.b); });
    schedule(now(), Job{kJobDelayWake, static_cast<unsigned>(waiting->id), deleted});
    advance(1);
    assert(current() == waiting && g_cpu.r[2] == deleted);
}

void exercise(bool masked) {
    const auto at = now();
    events.clear();
    interrupt_state(masked);
    constexpr unsigned count = 32;
    for (unsigned i = 0; i < count; ++i) {
        if (i % 2 == 0) schedule(at, Job{kJobFsvComplete, i});
        else schedule(at, Job{kJobSifReply, i});
    }
    schedule(at, Job{kJobSpuTick, count, count + 2});
    schedule(at, Job{kJobDmaDone, count + 1});
    advance(1);
    if (masked) assert((events == std::vector<unsigned>{count, count + 1, count + 2}));
    // Hold the same software deliveries across 32 slices, with a second
    // hardware deadline. Preserve the title's original slice boundary.
    schedule(at + 513, Job{kJobSpuTick, count + 3});
    advance(32 * 512);
    interrupt_state(false);
    advance(1);
    assert(now() == at + 32 * 512 + 2);
    assert(events.size() == count + 4);
    for (unsigned i = 0; i < events.size(); ++i) {
        const auto expected = masked ? (i < 4 ? count + i : i - 4) : i;
        assert(events[i] == expected);
    }
}
}

int main(int argc, char **) {
    events.reserve(40);
    register_job(kJobFsvComplete, mark);
    register_job(kJobSifReply, mark);
    register_job(kJobSpuTick, mark);
    register_job(kJobDmaDone, mark);
    start_thread(create_thread(0x1000, 0x400, 8, 0, 0, 0), 0);
    advance(1);
    running_thread_lifetime();
    checkpoint();
    alarm_reuse();
    masked_deadlines();
    immediate_wakeup();
    const unsigned samples = argc > 1 ? 12000 : 8;
    for (bool masked : {false, true}) {
        std::vector<double> elapsed;
        elapsed.reserve(samples);
        const auto cpu = std::clock();
        for (unsigned i = 0; i < samples; ++i) {
            const auto start = Clock::now();
            exercise(masked);
            elapsed.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
        }
        const auto cpu_ms = (std::clock() - cpu) * 1000.0 / CLOCKS_PER_SEC;
        std::sort(elapsed.begin(), elapsed.end());
        const auto percentile = [&](unsigned permille) {
            return elapsed[(samples * permille + 999) / 1000 - 1];
        };
        std::printf("masked=%d samples=%u cpu_ms=%.3f p50_us=%.3f p99_us=%.3f p999_us=%.3f\n",
                    masked, samples, cpu_ms, percentile(500), percentile(990), percentile(999));
    }
}
