#include "simulation_clock.hpp"
#include "simulation_wait.hpp"
#include "presentation.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using host_simulation::Clock;

static void verify_deadline_wait() {
    constexpr std::uint64_t frequency = 10'000'000; // one tick = 100 ns
    constexpr std::uint64_t period = 166667;
    // Exact, early, and badly late kernel wake. The edge is never returned
    // early, no active wait outside the final tail, and no extra wait when late.
    for (const int wake_error : {0, -10000, 156250}) {
        Clock clock;
        std::uint64_t now = 1'000'000;
        assert(clock.deadline(now, period) == now);
        const auto target = clock.deadline(now, period);
        unsigned blocks = 0, relaxes = 0;
        assert(host_simulation::try_wait_for_deadline(target, frequency, [&] { return now; },
            [&](std::int64_t duration) {
                assert(duration > 0);
                assert(now + duration == target - 2500);
                now += duration + (blocks++ == 0 ? wake_error : 0);
                return true;
            }, [&] {
                assert(target - now <= 2500);
                ++relaxes;
                now += 100;
            }));
        assert(blocks == (wake_error < 0 ? 2u : 1u));
        assert(relaxes == (wake_error > 0 ? 0u : 25u));
        assert(now == target + (wake_error > 0 ? 153750 : 0));
        assert(clock.deadline(now, period) == target + period);
    }

    // Failed native setup may itself take time. Fallback starts at the
    // current counter rather than applying the original sleep request again.
    std::uint64_t now = 0;
    const auto counter = [&] { return now; };
    assert(!host_simulation::try_wait_for_deadline(period, frequency, counter,
        [&](std::int64_t) { now = period - 1000; return false; }, [] { assert(false); }));
    host_simulation::wait_for_deadline_fallback(period, frequency, counter,
        [](std::uint32_t) { assert(false); }, [&] { now += 1000; });
    assert(now == period);
    assert(host_simulation::try_wait_for_deadline(period, frequency, counter,
        [](std::int64_t) { assert(false); return false; }, [] { assert(false); }));

    // Unsupported timer with most of the period left still blocks through SDL.
    now = 0;
    assert(!host_simulation::try_wait_for_deadline(period, frequency, counter,
        [](std::int64_t) { return false; }, [] { assert(false); }));
    host_simulation::wait_for_deadline_fallback(period, frequency, counter,
        [&](std::uint32_t ms) { assert(ms == 15); now += ms * 10'000; },
        [&] { assert(period - now <= 20'000); now += 100; });
    assert(now >= period && now < period + 100);
}

int main() {
    verify_deadline_wait();
    // The simulation owner, not a host/presentation branch, selects all
    // source periods and audio recovery transitions.
    using Pacing=Clock::Pacing;
    Clock policy;
    assert(policy.pacing(false,false,false)==Pacing::source_clock);
    assert(policy.pacing(true,false,true)==Pacing::steered_clock);
    assert(policy.pacing(true,true,false)==Pacing::audio_device);
    for (const bool pal : {false,true}) {
        const auto period=3'000'000u/(pal?50u:60u);
        assert(Clock::period(3'000'000,pal)==period);
        assert(Clock::steered_period(3'000'000,pal,90)==period);
        assert(Clock::steered_period(3'000'000,pal,0)==period*99/100);
        assert(Clock::steered_period(3'000'000,pal,270)==period*101/100);
    }
    assert(!policy.audio_wait_finished(0.5));
    assert(policy.audio_wait_finished(1.0));
    assert(policy.pacing(true,false,true)==Pacing::source_clock);
    policy.reset(); // opening/closing a menu does not revive a stopped device
    assert(policy.pacing(true,false,true)==Pacing::source_clock);
    assert(!policy.audio_wait_finished(1.0));
    assert(policy.pacing(true,false,false)==Pacing::audio_device);
    assert(!policy.audio_wait_finished(0.0));
    assert(policy.pacing(true,false,true)==Pacing::steered_clock);
    Clock c;
    assert(c.deadline(0, 20000) == 0); // zero is a valid counter value
    assert(c.deadline(4000, 20000) == 20000);
    assert(c.deadline(19000, 20000) == 40000); // early wake: no unsigned wrap
    c.reset();
    assert(c.deadline(900000, 20000) == 900000); // menu/load reset
    assert(c.deadline(920500, 20000) == 920000); // retain small oversleep phase
    assert(c.deadline(1000000, 20000) == 1000000); // discard missed-period debt
    assert(c.deadline(1001000, 20000) == 1020000);
    c.reset();
    assert(c.deadline(10, 0) == 10);
    assert(c.deadline(12, 0) == 12);
    c.reset();
    auto max = std::numeric_limits<unsigned long long>::max();
    assert(c.deadline(max - 100, 20000) == max - 100);
    assert(c.deadline(max - 50, 20000) == max - 50); // never wrap a deadline
    // Display detection adds choices only; changing monitor cannot alter cap.
    const std::vector<int> rates{30,60,120,144,165,240,0};
    assert((host_presentation::rates_for_display(rates,170,60)==std::vector<int>{30,60,120,144,165,170,240,0}));
    assert(host_presentation::rates_for_display(rates,144,60)==rates);
    assert((host_presentation::rates_for_display(rates,144,170)==std::vector<int>{30,60,120,144,165,170,240,0}));
    assert(host_presentation::rates_for_display(rates,0,60)==rates); // SDL failure/unknown
    assert(host_presentation::rates_for_display(rates,-1,60)==rates);
    assert(host_presentation::rates_for_display(rates,1001,60)==rates);
    assert(host_presentation::rates_for_display({0,60,60,0},60,0)==std::vector<int>({60,0}));
    // Reapplying unrelated settings must preserve the presentation deadline.
    for (int fps : {30,60,120,144,165,200,240,360}) {
        host_presentation::Boundary p;
        p.configure(fps);
        const auto start=host_presentation::Clock::time_point{};
        const auto period=std::chrono::nanoseconds(std::int64_t(std::ceil(1e9/fps)));
        assert(p.begin(start));
        for(int i=1;i<10;++i){
            p.configure(fps);
            assert(!p.ready(start+period*i/10));
            assert(!p.begin(start+period*i/10));
        }
        assert(p.begin(start+period));
        p.configure(fps+1); // actual frequency change intentionally re-arms
        assert(p.begin(start+period));
        p.configure(0);
        assert(p.begin(start+period));
        p.configure(0);
        assert(p.begin(start+period));
    }
    // Exact same simulation sequence at every independent display rate.
    // Counter frequency 3 MHz gives integral 50/60 Hz periods.
    for (int source : {50, 60}) for (int display : {60, 120, 165, 200, 240}) {
        Clock simulation;
        host_presentation::Boundary presentation;
        presentation.configure(display);
        const std::uint64_t period = 3000000 / source;
        assert(simulation.deadline(100, period) == 100);
        for (unsigned frame = 1; frame <= 6000; ++frame) {
            const auto previous = 100 + (frame - 1) * period;
            for (unsigned i = 1; i < 9; ++i) {
                const auto ticks = previous + period * i / 9;
                const auto now = host_presentation::Clock::time_point(std::chrono::nanoseconds(ticks * 1000 / 3));
                if (presentation.begin(now)) presentation.completed(true, now);
            }
            assert(simulation.deadline(previous + period / 4, period) == 100 + frame * period);
        }
    }
    std::puts("simulation clock: early wakes, stalls, reset, overflow; 50/60Hz independent of 60/120/165/200/240Hz PASS");
}

