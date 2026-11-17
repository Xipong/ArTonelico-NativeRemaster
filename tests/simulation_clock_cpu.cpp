#include "simulation_clock.hpp"
#include "presentation.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using host_simulation::Clock;
int main() {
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

