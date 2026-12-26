#include "simulation_clock.hpp"
#include "simulation_wait.hpp"
#include "presentation.hpp"
#include "visual_clock.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using host_simulation::Clock;

static void verify_deadline_wait() {
    constexpr std::uint64_t frequency = 10'000'000; // one tick = 100 ns
    constexpr std::uint64_t period = 166667;
    // Exact, early, and badly late kernel wake. Observe the deadline and next
    // source edge, without fixing how many sleeps or spins implement the wait.
    for (const int wake_error : {0, -10000, 156250}) {
        Clock clock;
        std::uint64_t now = 1'000'000;
        assert(clock.deadline(now, period) == now);
        const auto target = clock.deadline(now, period);
        bool blocked = false;
        assert(host_simulation::try_wait_for_deadline(target, frequency, [&] { return now; },
            [&](std::int64_t duration) {
                assert(duration > 0);
                const auto delivered=std::max<std::int64_t>(0,duration+(blocked ? 0 : wake_error));
                blocked=true;
                now += delivered;
                return true;
            }, [&] {
                now += 100;
            }));
        assert(blocked);
        assert(now >= target && now <= target+std::max(wake_error,0)+100);
        assert(clock.deadline(now, period) == target + period);
    }

    // Failed native setup may itself take time. Fallback starts at the
    // current counter rather than applying the original sleep request again.
    std::uint64_t now = 0;
    const auto counter = [&] { return now; };
    assert(!host_simulation::try_wait_for_deadline(period, frequency, counter,
        [&](std::int64_t) { now = period - 1000; return false; }, [] { assert(false); }));
    host_simulation::wait_for_deadline_fallback(period, frequency, counter,
        [&](std::uint32_t ms) { now += ms*10'000; }, [&] { now += 1000; });
    assert(now >= period && now < period+10'000);
    assert(host_simulation::try_wait_for_deadline(period, frequency, counter,
        [](std::int64_t) { assert(false); return false; }, [] { assert(false); }));

    // Unsupported timer with most of the period left still blocks through SDL.
    now = 0;
    assert(!host_simulation::try_wait_for_deadline(period, frequency, counter,
        [](std::int64_t) { return false; }, [] { assert(false); }));
    for (const auto remaining : {period, std::uint64_t{22'500}}) {
        now = period - remaining;
        bool slept=false;
        host_simulation::wait_for_deadline_fallback(period, frequency, counter,
            [&](std::uint32_t ms) { slept=true;assert(ms>0);now += ms * 10'000; },
            [&] { now += 100; });
        assert(slept && now >= period && now < period + 10'000);
    }
}

static void verify_independent_visual_clock() {
    using namespace std::chrono;
    namespace hp=host_presentation;
    constexpr std::int64_t second=1'000'000'000;
    constexpr std::uint64_t frequency=3'000'000,source_period=frequency/60;
    const auto origin=hp::Clock::time_point(seconds(10));
    const auto wall=[&](std::int64_t ns) {return origin+nanoseconds(ns);};
    for(const int hz:{40,45,60,70,90,117,120,144,165,170,239,240,360}) {
        Clock simulation;
        hp::Boundary display;
        hp::VisualClock visual;
        display.configure(hz);
        unsigned ticks=0,images=0;
        std::int64_t previous=-1;
        for(unsigned output=0;output<=unsigned(5*hz);++output) {
            const auto time=std::int64_t(output)*second/hz;
            while(std::int64_t(ticks)*second/60<=time) {
                const auto game=std::int64_t(ticks)*second/60;
                visual.publish(9,game,10*second+game,second/60);
                // This is the production EE deadline owner. Display work has
                // no way to reserve, duplicate or delay one of its ticks.
                assert(simulation.deadline(std::uint64_t(ticks)*source_period,source_period)==
                    std::uint64_t(ticks)*source_period);
                ++ticks;
            }
            assert(display.begin(wall(time)));
            const auto sampled=visual.sample(wall(time));
            assert(sampled.epoch==9 && sampled.time_ns>=previous);
            const auto expected=std::max<std::int64_t>(0,time-second/60);
            assert(std::abs(sampled.time_ns-expected)<=1);
            previous=sampled.time_ns;
            display.completed(true,wall(time));++images;
            // Publishing another logical state at an already spent display
            // time cannot grant a privileged additional presentation.
            hp::source_stamp={ticks,wall(time),nanoseconds(second/60)};
            assert(!display.begin(wall(time)));
        }
        assert(ticks==301 && images==unsigned(5*hz+1));
        assert(display.snapshot().presents==images);
        const auto game_before_pause=visual.sample(wall(5*second));
        visual.running(false,wall(5*second));
        assert(display.begin(wall(9*second)));
        assert(visual.sample(wall(9*second))==game_before_pause);
        assert(simulation.deadline(5*frequency,source_period)==301*source_period);
        visual.running(true,wall(9*second));
        assert(visual.sample(wall(9*second)).time_ns==5*second);
        // A stall skips missed display deadlines. There is no catch-up burst
        // and no list of intermediate poses to finish before the next image.
        assert(!display.begin(wall(9*second)));
        assert(display.begin(display.deadline()));
        visual.publish(9,2*second,20*second,second/60);
        assert(visual.sample(wall(10*second)).time_ns==5*second);
        visual.publish(10,second,21*second,second/60);
        assert(visual.sample(wall(11*second)).time_ns==second-second/60);
        visual.reset();
        assert(!visual.sample(wall(11*second)));
    }
    hp::VisualClock future;
    future.publish(3,second,11*second,second/60);
    assert(future.sample(wall(second-second/120)).time_ns==second-second/60-second/120);
    assert(future.sample(wall(second),false).time_ns==second);
}

static void verify_cap_phase_after_late_drawable() {
    using namespace std::chrono;
    namespace hp=host_presentation;
    hp::Boundary cap;
    cap.configure(60);
    const auto origin=hp::Clock::time_point(seconds(10));
    const auto edge=[&](int slot) { return origin+nanoseconds(slot*1'000'000'000ll/60); };
    // A drawable arrives three 240 Hz refreshes late. The next 60 Hz
    // slot stays on the original grid, independent of the prior admission
    // and the return timestamp. No extra sample before that slot either.
    assert(cap.begin(origin));
    for (int i=1;i<=360;++i) {
        const auto due=edge(i);
        hp::source_stamp={std::uint64_t(i),due,edge(i+1)-due};
        const auto ready=due+(i%3==1 ? microseconds(12500) : microseconds(0));
        assert(cap.deadline()==due && !cap.ready(due-1ns));
        assert(cap.ready(ready) && cap.begin(ready));
        cap.completed(true,ready+1ms);
        assert(cap.deadline()==edge(i+1));
    }
    assert(cap.snapshot().deadline_resyncs==0);
    hp::source_stamp={};
}

int main() {
    verify_cap_phase_after_late_drawable();
    verify_deadline_wait();
    verify_independent_visual_clock();
    // The simulation owner, not a host/presentation branch, selects all
    // source periods and audio recovery transitions.
    Clock policy;
    assert(!policy.steer_audio(false,false));
    assert(policy.steer_audio(true,true));
    for (const bool pal : {false,true}) {
        const auto period=3'000'000u/(pal?50u:60u);
        assert(Clock::period(3'000'000,pal)==period);
        assert(Clock::steered_period(3'000'000,pal,90)==period);
        assert(Clock::steered_period(3'000'000,pal,0)==period*99/100);
        assert(Clock::steered_period(3'000'000,pal,270)==period*101/100);
    }
    assert(!policy.audio_wait_finished(0.5));
    assert(policy.audio_wait_finished(1.0));
    assert(!policy.steer_audio(true,true));
    policy.reset(); // opening/closing a menu does not revive a stopped device
    assert(!policy.steer_audio(true,true));
    assert(!policy.audio_wait_finished(1.0));
    assert(policy.steer_audio(true,false));
    assert(!policy.audio_wait_finished(0.0));
    assert(policy.steer_audio(true,true));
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
    for (int fps : {30,60,70,117,120,144,165,170,200,240,360}) {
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
    for (int source : {50, 60}) for (int display : {45, 60, 70, 117, 120, 165, 170, 200, 240}) {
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
    std::puts("simulation clock: early wakes, stalls, reset, overflow; 50/60Hz independent of arbitrary output rates PASS");
}

