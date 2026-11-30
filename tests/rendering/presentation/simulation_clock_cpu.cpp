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

    // A native timer and a source/worker notification share the same wait.
    // Cancellation before blocking, during the blocked phase and in the
    // final active tail must return without waiting for the old deadline.
    for (unsigned phase=0;phase<3;++phase) {
        now=0;
        bool woke=phase==0;
        unsigned blocked=0, relaxed=0;
        assert(host_simulation::try_wait_for_deadline(period,frequency,counter,
            [&](std::int64_t duration) {
                ++blocked;
                if (phase==1) { woke=true; now+=100; }
                else now+=duration;
                return true;
            },[&] { ++relaxed; woke=true; },[&] { return woke; }));
        assert(now<period);
        assert(blocked==(phase!=0) && relaxed==(phase==2));
    }
}

static void verify_original_source_clock() {
    using namespace std::chrono;
    namespace hp=host_presentation;
    hp::SourceEdge edge;
    const auto base=hp::Clock::time_point{seconds(1)};
    constexpr auto period=16'666'666ns;
    constexpr std::uint64_t token=21;
    assert(!edge.timing_epoch());
    edge.configure_motion(0,1,true);
    const auto epoch=edge.timing_epoch();
    assert(epoch && edge.original_clocked() && !edge.motion_hz() && !edge.motion_epoch());
    edge.defer(token);
    edge.time_motion_source(epoch,token,base,period);
    const auto timing=edge.original_timing(token);
    assert(timing.natural==base && timing.deadline==base+period && timing.epoch==epoch);
    assert(timing.nominal_period==period && !edge.eligible(token));
    assert(edge.release(token) && edge.eligible(token));
    assert(edge.motion_deadline(token)==hp::Clock::time_point{});
    edge.configure_motion(0,1,true);
    assert(edge.original_timing(token).epoch==epoch);
    edge.configure_motion(360,3);
    assert(!edge.original_clocked() && !edge.original_timing(token).epoch && edge.timing_epoch()!=epoch);
    edge.time_motion_source(epoch,token,base,period);
    assert(edge.motion_deadline(token)==hp::Clock::time_point{}); // stale producer

    hp::Boundary cap,hard_cap;
    cap.configure(60);
    hard_cap.configure(60);
    // The captured 60.089 Hz EE cadence runs for more than five wall seconds.
    // The same arrivals against the ordinary rate show the accumulated phase.
    constexpr auto measured=16'641'921ns;
    auto hard_admission=base;
    for (unsigned i=0;i<330;++i) {
        const auto stamp=base+measured*i;
        assert(cap.original_deadline(stamp,period,epoch)==stamp);
        assert(!cap.begin_original(stamp,period,epoch,stamp-1ns));
        assert(cap.begin_original(stamp,period,epoch,stamp));
        cap.completed(true,stamp+700us);
        hard_admission=std::max(stamp,hard_cap.deadline());
        assert(hard_cap.begin(hard_admission));
    }
    assert(hard_admission-(base+measured*329)>8ms);
    const auto stats=cap.snapshot();
    assert(stats.presents==330 && stats.deadline_samples==240 && stats.deadline_p99_ms==0);
    assert(stats.p99_ms<16.75);

    const auto pause=base+10s;
    assert(cap.original_deadline(pause,period,epoch)==pause);
    assert(cap.begin_original(pause,period,epoch,pause));
    assert(cap.original_deadline(pause+1ms,period,epoch)==pause+16'500'000ns);
    assert(!cap.begin_original(pause+1ms,period,epoch,pause+1ms)); // no burst after a pause
    assert(!cap.begin(pause+16'500'000ns)); // ordinary still owes the hard cap
    assert(cap.begin(pause+period));
    const auto ordinary_due=cap.deadline();
    assert(cap.original_deadline(pause+2*measured,period,epoch)==ordinary_due);
    assert(!cap.begin_original(pause+2*measured,period,epoch,ordinary_due-1ns));
    assert(cap.begin_original(pause+2*measured,period,epoch,ordinary_due));
    const auto next_stamp=ordinary_due+measured;
    assert(cap.original_deadline(next_stamp,period,epoch)==next_stamp);
    assert(cap.original_deadline(next_stamp,period,epoch+1)==cap.deadline());
    cap.clear_original_admission();
    assert(cap.original_deadline(next_stamp,period,epoch)==cap.deadline());
    cap.configure(240);
    assert(cap.begin(base+20s));
    const auto different_cap=cap.deadline();
    assert(cap.begin_original(base+20s,period,epoch,different_cap));
    assert(cap.deadline()-different_cap<5ms); // mismatched rate still uses ordinary admission
}

static void verify_motion_cap_phase_skew() {
    using namespace std::chrono;
    namespace hp=host_presentation;
    const auto first=hp::Clock::time_point{seconds(1)};
    for (const auto skew : {100us,700us}) {
        for (const unsigned ticks : {1u,2u}) {
            hp::Boundary cap;
            cap.configure(360);
            assert(cap.begin(first+skew));
            const auto original=first+16'666'666ns*ticks;
            const auto held=ticks==2 ? first+16'666'666ns : hp::Clock::time_point{};
            const unsigned slots=ticks*6-1;
            auto now=first+skew;
            for (unsigned i=1;i<=slots;++i) {
                const auto window=hp::motion_window(360,first,original,first+skew,now,i-1,held);
                assert(window.ordinal==i);
                const auto legal=cap.deadline();
                assert(window.deadline<legal && legal<window.expires);
                assert(cap.preview_motion(window.deadline,window.expires,original,360)==legal);
                assert(cap.deadline()==legal && !cap.ready(legal-1ns)); // preview cannot spend or open the cap
                if (i==slots) assert(!cap.spare_before(legal,original));
                now=legal+100ns;
                assert(cap.preview_motion(now,window.expires,original,360)==now);
                assert(cap.begin(now));
            }
            const auto next=cap.deadline();
            assert(next>original && next<original+hp::motion_grid(360));
            assert(!cap.ready(original) && cap.ready(next));
            assert(cap.preview_motion(original,next+1ms,original,360)==hp::Clock::time_point{});
            assert(cap.begin(next)); // B's first legal cap turn
        }
    }

    hp::Boundary cap;
    cap.configure(360);
    assert(cap.begin(first));
    assert(cap.preview_motion(first+6ms,first+7ms,first+7ms,360)==hp::Clock::time_point{}); // missed phase
    assert(cap.preview_motion(first+2ms,first+2'777'777ns,first+8ms,360)==hp::Clock::time_point{}); // exact expiry
    cap.configure(240);
    assert(cap.begin(first));
    assert(cap.preview_motion(first+4ms,first+7ms,first+7ms,360)==hp::Clock::time_point{});
}

static void verify_held_world_windows() {
    using namespace std::chrono;
    namespace hp=host_presentation;
    const auto first=hp::Clock::time_point{seconds(1)};
    const auto held=first+16'667'400ns, next=first+33'333'334ns;
    for (const auto [hz, turns, transition] : {std::array{360,11,6}, std::array{240,7,4}, std::array{144,4,3}}) {
        hp::Boundary cap;
        cap.configure(hz);
        assert(cap.begin(first));
        auto last=first;
        for (unsigned ordinal=1;ordinal<=unsigned(turns);++ordinal) {
            const auto slot=hp::motion_window(hz,first,next,first,last,ordinal-1,held);
            assert(slot.ordinal==ordinal && slot.deadline>last && slot.expires<=next);
            assert((slot.deadline>=held)==(ordinal>=unsigned(transition)));
            const auto ready=std::max(cap.deadline(),slot.deadline);
            const bool spare=hz!=144 || ordinal<unsigned(turns);
            assert(cap.spare_before(ready,next)==spare);
            if (spare) assert(cap.begin(ready));
            if (ordinal==unsigned(transition)) {
                assert(slot.deadline==(hz==144 ? first+20'833'334ns : held));
            }
            last=slot.deadline;
        }
        assert(cap.begin(next)); // optional turns cannot spend B's cap slot
        assert(!hp::motion_window(hz,first,next,first,next-1ns,turns,held).ordinal);
        assert(!hp::motion_window(hz,first,next,first,next,0,held).ordinal);
        assert(!hp::motion_window(hz,first,next,first,first,0,next).ordinal);
        assert(hp::nominal_motion_room(hz,first,next,first,first,held));
    }
    const auto at_360=hp::motion_window(360,first,next,first,held,0,held);
    assert(at_360.ordinal==6 && at_360.deadline==held);
    assert(hp::motion_window(360,first,next,first,held,0).ordinal==0); // ordinary source track stays bounded

    const auto period=16'666'667ns;
    const std::array holds{first+period,first+2*period};
    const auto third=first+3*period; // exactly the rounded 50 ms horizon
    for (const unsigned hz:{120,144,165,200,240,360}) {
        unsigned consumed=0,seen=0;
        auto last=first;
        for (;;) {
            const auto window=hp::motion_window(hz,first,third,first,last,consumed,holds);
            if(!window.ordinal)break;
            assert(window.ordinal==consumed+1 && last<window.deadline && window.deadline<third && window.expires<=third);
            if(hz%60==0 && window.ordinal==hz/60)assert(window.deadline==holds[0]);
            if(hz%60==0 && window.ordinal==hz/30)assert(window.deadline==holds[1]);
            seen|=window.deadline>=holds[0] ? 1u:0u;seen|=window.deadline>=holds[1] ? 2u:0u;
            consumed=window.ordinal;last=window.deadline;
        }
        assert(seen==3 && consumed<=at1::scene_motion::max_interior_slots);
        assert(!hp::motion_window(hz,first,third+1ns,first,first,0,holds).ordinal);
        auto missing=holds;missing[0]={};
        assert(!hp::motion_window(hz,first,third,first,first,0,missing).ordinal);
        auto reversed=holds;std::swap(reversed[0],reversed[1]);
        assert(!hp::motion_window(hz,first,third,first,first,0,reversed).ordinal);
        hp::SourceEdge pressure;
        pressure.configure_motion(hz,3);
        pressure.time_motion_source(pressure.motion_epoch(),1,first,period,first+9ms);
        assert(!pressure.producer_ready_for_motion(first+9ms));
        assert(pressure.producer_ready_for_motion(first+259ms));
    }

    hp::SourceEdge edge;
    constexpr auto tick=16'666'666ns;
    edge.configure_motion(360,2);
    const auto twice=edge.motion_epoch();
    edge.defer(99);
    edge.time_motion_source(twice,99,first,tick);
    assert(edge.motion_deadline(99)==first+2*tick && !edge.eligible(99));
    assert(edge.release(99) && edge.eligible(99)); // transport does not wait for playout
    edge.configure_motion(360,3);
    const auto thrice=edge.motion_epoch();
    assert(thrice!=twice && edge.motion_deadline(99)==hp::Clock::time_point{});
    edge.time_motion_source(twice,99,first,tick);
    assert(edge.motion_deadline(99)==hp::Clock::time_point{});
    edge.time_motion_source(thrice,99,first,tick);
    assert(edge.motion_deadline(99)==first+3*tick && edge.motion_timing(99).nominal_period==tick);
    for (std::uint64_t token=100;token<=107;++token)
        edge.time_motion_source(thrice,token,first+std::int64_t(token-99)*tick,tick);
    assert(edge.motion_deadline(99)==hp::Clock::time_point{} && edge.motion_deadline(107)==first+11*tick);
    edge.time_motion_source(thrice,108,hp::Clock::time_point::max()-tick,tick);
    assert(edge.motion_deadline(108)==hp::Clock::time_point{});
    edge.configure_motion(0,3);
    assert(!edge.motion_hz() && !edge.motion_epoch() && edge.motion_deadline(107)==hp::Clock::time_point{});
}

static void verify_causal_motion_clock() {
    using namespace std::chrono;
    namespace hp = host_presentation;
    constexpr auto frequency = 1'000'000'000ull;
    const auto clock_now = hp::Clock::now;
    const auto steady_counter = [&] {
        return std::uint64_t(duration_cast<nanoseconds>(clock_now().time_since_epoch()).count());
    };
    hp::Boundary cap;
    cap.configure(60);
    assert(cap.effective_motion_rate(240)==60);
    assert(!cap.effective_motion_rate(0));
    const auto first=hp::Clock::time_point{seconds(1)};
    assert(!hp::motion_window(60,first,first+16ms,first,first).ordinal);
    const auto budget=hp::motion_window(60,first,first+33ms,first,first);
    assert(budget.ordinal==1 && budget.deadline==first+16'666'667ns && budget.expires==first+33ms);
    assert(!cap.spare_before(first,first+16ms) && cap.spare_before(first,first+17ms));
    assert(cap.begin(first));
    assert(!cap.spare_before(first+16ms,first+40ms)); // cap not open yet
    assert(cap.spare_before(first+19ms,first+34ms)); // late, but phase preserved
    assert(!cap.spare_before(first+34ms,first+50ms)); // a full missed period resyncs
    cap.configure(90);
    assert(cap.effective_motion_rate(120)==90 && !cap.effective_motion_rate(90));
    cap.configure(0);
    assert(cap.effective_motion_rate(165)==165);
    cap.configure(240);
    assert(cap.effective_motion_rate(240)==240);
    assert(cap.effective_motion_rate(360)==240);
    cap.configure(360);
    assert(cap.effective_motion_rate(360)==360 && cap.effective_motion_rate(240)==240);
    assert(cap.begin(first));
    const auto at_60_hz=first+16'666'667ns;
    for (unsigned ordinal=1; ordinal<=5; ++ordinal) {
        const auto due=first+hp::motion_grid(360,ordinal);
        const auto window=hp::motion_window(360,first,at_60_hz,first,due,ordinal-1);
        assert(window.ordinal==ordinal && window.deadline==due && window.expires<=at_60_hz);
        assert(cap.deadline()==first+nanoseconds(ordinal*1'000'000'000ll/360));
        assert(cap.spare_before(due+100ns,at_60_hz));
        assert(cap.begin(due+100ns)); // small poll jitter retains phase
    }
    assert(cap.deadline()==first+16'666'666ns && cap.begin(at_60_hz));
    assert(!hp::motion_window(360,first,at_60_hz,first,at_60_hz-1ns,5).ordinal);
    assert(hp::motion_window(360,first,at_60_hz,first,first+15ms).ordinal==5);
    assert(hp::motion_window(300,first,at_60_hz,first,first+13ms).ordinal==3);
    assert(hp::motion_window(360,first,at_60_hz,first+8ms,first+8ms).ordinal==3);
    const auto production_a=first, production_b=first+16'500us;
    const auto receipt=production_b+17ms, source_b=receipt+13ms;
    const auto spare=hp::pair_midpoint(240,16'666'667ns,production_a,production_b,
                                       first+16ms,receipt,source_b,receipt);
    assert(spare && spare.due==receipt+5'500us && spare.expires+hp::motion_grid(240)<=source_b);
    assert(!hp::pair_midpoint(60,16'666'667ns,production_a,production_b,
                              first+16ms,receipt,source_b,receipt));
    assert(!hp::pair_midpoint(240,16'666'667ns,production_a,production_b,
                              first+16ms,receipt,receipt+10ms,receipt));
    hp::SourceEdge edge;
    for (const unsigned source_hz : {50, 60}) {
        edge.configure_motion(0);
        edge.configure_motion(240);
        const auto epoch = edge.motion_epoch();
        Clock simulation, control;
        const auto period = nanoseconds(frequency / source_hz);
        const auto observation = steady_counter();
        const auto a = simulation.deadline(observation, period.count());
        assert(control.deadline(observation, period.count()) == a);
        const auto b = simulation.deadline(observation, period.count());
        assert(control.deadline(observation, period.count()) == b);
        // Use a real monotonic clock origin, then drive explicit phase offsets
        // so the 240-Hz window assertions do not depend on OS timer resolution.
        auto phase = host_simulation::observe_deadline(a, frequency, steady_counter, clock_now);
        for (unsigned retry = 0; phase == hp::Clock::time_point{} && retry < 8; ++retry)
            phase = host_simulation::observe_deadline(a, frequency, steady_counter, clock_now);
        assert(phase != hp::Clock::time_point{});
        constexpr std::uint64_t left = 4'294'967'295ull, right = left + 1;
        edge.defer(left);
        edge.time_motion_source(epoch,left,phase,period);
        assert(!edge.eligible(left) && edge.motion_deadline(left) == phase + period);
        assert(edge.release(left) && edge.eligible(left)); // EE gates only the natural edge
        assert(edge.motion_deadline(left - 8) == hp::Clock::time_point{}); // storage slot is not identity
        assert(edge.motion_deadline(right) == hp::Clock::time_point{});
        edge.time_motion_source(epoch,right,phase + nanoseconds(b-a),period);
        const auto first = edge.motion_deadline(left), next = edge.motion_deadline(right);
        const auto shown = first + 1us;
        auto slot = hp::motion_window(240, first, next, shown, shown);
        assert(slot.ordinal == 1 && slot.deadline == first + 4'166'667ns);
        assert(slot.expires == first + 8'333'334ns);
        slot = hp::motion_window(240, first, next, shown, first + 13ms);
        assert(slot.ordinal == 3 && slot.deadline == first + 12'500'000ns && slot.expires <= next);
        assert(!hp::motion_window(240, first, next, shown, next).ordinal);
        assert(!hp::motion_window(240, first, next, {}, first + 6ms).ordinal); // no successful source
        assert(!hp::motion_window(240, first, first + 51ms, shown, first + 6ms).ordinal); // hitch
        assert(!hp::motion_window(240, first, next, shown, first + 13ms, 3).ordinal); // no replay
        assert(simulation.deadline(b, period.count()) == control.deadline(b, period.count()));
        edge.configure_motion(0);
        edge.configure_motion(240);
        edge.time_motion_source(epoch,42,clock_now(),17ms);
        assert(edge.motion_deadline(42) == hp::Clock::time_point{}); // stale producer after transition
    }
}

int main() {
    verify_deadline_wait();
    verify_causal_motion_clock();
    verify_held_world_windows();
    verify_motion_cap_phase_skew();
    verify_original_source_clock();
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

