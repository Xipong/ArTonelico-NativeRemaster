// Exact production presentation boundary and settings owner; no window/game.
#include "presentation.hpp"
#include "settings.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <thread>
#include <random>

namespace hp = host_presentation;
namespace settings = at1_player_settings;
using namespace std::chrono;
const hp::Clock::time_point zero{};

void rates_and_clock_independence() {
    const auto &rates = settings::presentation_rates;
    for (int requested : {60, 120, 165, 200, 240, 360})
        assert(std::count(rates.begin(), rates.end(), requested) == 1);
    assert(host_settings::cycle(165, 1, rates) == 200);
    assert(host_settings::cycle(240, -1, rates) == 200);
    assert(host_settings::cycle(0, 1, rates) == rates.front());

    for (int rate : rates) {
        int parsed = -1;
        assert(hp::parse_limit(std::to_string(rate).c_str(), parsed) && parsed == rate);
        settings::Video video;
        video.fps = rate;
        assert(settings::video_patch(video).at("fps_limit") == std::to_string(rate));

        // Enough available host frames to measure the cap independently of EE.
        hp::Boundary available;
        available.configure(rate);
        for (int i = 0; i < 100000; ++i) {
            auto now = zero + microseconds(i * 10);
            if (available.begin(now)) available.completed(true, now);
        }
        const auto capped = available.snapshot();
        assert(capped.ee == 0);
        assert(capped.presents == std::uint64_t(rate ? rate : 100000));
        assert(capped.capped + capped.presents == 100000);

        // Sixty source pictures remain sixty simulation steps at every cap.
        hp::Boundary source;
        source.configure(rate);
        for (int i = 0; i < 60; ++i) {
            source.ee_vblank();
            auto now = zero + nanoseconds(std::int64_t(i) * 1000000000 / 60);
            if (source.begin(now)) source.completed(true, now);
        }
        const auto actual = source.snapshot();
        assert(actual.ee == 60 && actual.presents <= 60);
        if (!rate || rate > 60) assert(actual.presents == 60);
        if (rate == 60) assert(actual.presents == 60);
        if (rate == 30) assert(actual.presents == 30);
    }

    int parsed = -1;
    assert(hp::parse_limit(nullptr, parsed) && parsed == 60);
    for (const char *bad : {"", "-1", "+200", "200.0", " 200", "200 ", "2147483648"})
        assert(!hp::parse_limit(bad, parsed));
    assert(hp::parse_limit("2147483647", parsed) && parsed == 2147483647);
    hp::Boundary maximum;
    maximum.configure(parsed);
    assert(maximum.begin(zero) && !maximum.begin(zero) && maximum.begin(zero + nanoseconds(1)));
}

void phase_stall_and_live_change() {
    hp::Boundary jitter;
    jitter.configure(60);
    for (int i = 0; i < 600; ++i) {
        auto now = zero + microseconds(std::int64_t(i) * 16500);
        if (jitter.begin(now)) jitter.completed(true, now);
    }
    assert(jitter.snapshot().presents >= 590 && jitter.snapshot().presents <= 595);

    hp::Boundary live;
    live.configure(30);
    live.ee_vblank();
    assert(live.begin(zero));
    live.completed(true, zero);
    assert(!live.begin(zero + milliseconds(1)));
    const auto before = live.snapshot();
    live.configure(200); // setting applies immediately without restarting EE
    assert(live.snapshot().ee == before.ee && live.snapshot().presents == before.presents);
    assert(live.begin(zero + milliseconds(1)));
    live.completed(true, zero + milliseconds(1));
    assert(!live.begin(zero + milliseconds(5)));
    assert(live.begin(zero + milliseconds(6)));
    assert(live.begin(zero + seconds(2)));
    assert(!live.begin(zero + seconds(2))); // no backlog burst after a stall
    const auto late = live.snapshot();
    assert(late.deadline_samples == 2 && late.deadline_resyncs == 1);
    assert(late.deadline_p99_ms == 1989.0);
    live.configure(200); // reapplying the same setting preserves its evidence
    assert(live.snapshot().deadline_samples == 2);
    live.configure(0);
    assert(live.begin(zero+seconds(2)) && live.begin(zero+seconds(2)));
    assert(live.snapshot().deadline_samples == 0 && live.snapshot().deadline_resyncs == 0);
}

void every_output_uses_one_deadline() {
    for (int rate : {70,73,90,117,144,165,170,237,240}) {
        hp::Boundary scheduler;
        scheduler.configure(rate);
        for (int i=0;i<rate*10;++i) {
            const auto deadline=zero+nanoseconds(std::int64_t(i)*1'000'000'000/rate);
            assert(scheduler.begin(deadline));
            scheduler.completed(true,deadline);
            assert(!scheduler.begin(deadline));
        }
        assert(scheduler.snapshot().presents==std::uint64_t(rate*10));
        assert(scheduler.snapshot().ee==0);
    }
}

void cap_publication_without_completion() {
    hp::Boundary b;
    constexpr auto tick=4166666ns;
    const auto time=zero+100ms;
    b.configure(240);
    assert(b.ready(time) && b.deadline()==zero);
    assert(b.begin(time) && b.deadline()==time+tick);
    assert(!b.ready(time) && b.ready(time+tick));
    assert(b.work_budget_ms(7,time)>4.0);
    assert(!b.begin(time+1ns) && b.deadline()==time+tick);
    b.configure(240); // unchanged user settings may never reopen the cap
    assert(!b.ready(time) && b.deadline()==time+tick);
    // The async owner publishes native API completion separately, while
    // the render planner keeps reading the same reservation.
    std::thread complete([&] {
        for(int i=0;i<4096;++i) b.completed(i%2==0,time+microseconds(i));
    });
    for(int i=0;i<4096;++i) {
        assert(!b.ready(time) && b.deadline()==time+tick);
        assert(b.work_budget_ms(7,time+tick-1ns)==0.25);
    }
    complete.join();
    assert(b.snapshot().presents==2048 && b.snapshot().failed==2048);
    b.configure(60);
    assert(b.ready(time) && b.deadline()==zero && b.begin(time));
    assert(b.deadline()==time+16666666ns);
    b.configure(0);
    assert(b.ready(time-1s) && b.deadline()==zero && b.begin(time));
    assert(b.work_budget_ms(7,time)==0.25);

    // Zero is a valid armed deadline when the synthetic epoch starts less
    // than one period earlier; readiness cannot treat it as unlimited.
    b.configure(240);
    assert(b.begin(zero-tick) && b.deadline()==zero);
    assert(!b.ready(zero-1ns) && b.ready(zero));
}

void bounded_distribution_and_failure() {
    hp::Boundary timing;
    assert(timing.snapshot().recent_intervals == 0);
    auto now = zero;
    timing.completed(true, now);
    for (int gap = 1; gap <= 300; ++gap) {
        timing.completed(false, now + microseconds(1));
        now += milliseconds(gap);
        timing.completed(true, now);
    }
    const auto result = timing.snapshot();
    assert(result.presents == 301 && result.failed == 300 && result.intervals == 300);
    assert(result.recent_intervals == 240 && result.interval_ms == 45150);
    assert(result.median_ms == 180.5 && result.p95_ms == 288 && result.p99_ms == 298 && result.max_ms == 300);

    hp::Boundary reservations;
    reservations.configure(100); // 10 ms exact period, independent of EE and ACK
    assert(reservations.begin(zero));
    for (int i=1;i<=300;++i)
        assert(reservations.begin(zero+10ms*i+microseconds(i*10)));
    const auto d=reservations.snapshot();
    assert(d.deadline_samples==240 && d.deadline_resyncs==0 && d.presents==0);
    assert(std::abs(d.deadline_p95_ms-2.88)<1e-9 && std::abs(d.deadline_p99_ms-2.98)<1e-9);

    hp::Boundary single;
    single.completed(true, zero);
    single.completed(true, zero + milliseconds(7));
    const auto one = single.snapshot();
    assert(one.recent_intervals == 1 && one.median_ms == 7 && one.p95_ms == 7 && one.p99_ms == 7);

    hp::Boundary concurrent;
    std::thread writer([&] {
        for (int i = 0; i < 10000; ++i) {
            concurrent.ee_vblank();
            concurrent.completed(i % 4 != 0, zero + microseconds(i * 10));
        }
    });
    for (int i = 0; i < 1000; ++i) {
        const auto s = concurrent.snapshot();
        assert(s.presents + s.failed <= 10000 && s.recent_intervals <= 240);
        assert(s.median_ms <= s.p95_ms && s.p95_ms <= s.p99_ms && s.p99_ms <= s.max_ms);
    }
    writer.join();
    const auto s = concurrent.snapshot();
    assert(s.ee == 10000 && s.presents == 7500 && s.failed == 2500);
}

void scheduled_deadlines() {
    for (int rate : {60, 120, 165, 200, 240, 360}) {
        hp::Boundary scheduler;
        scheduler.configure(rate);
        assert(scheduler.ready(zero));
        assert(scheduler.begin(zero));
        assert(scheduler.work_budget_ms(8, zero) <= 8);
        const auto deadline = zero + nanoseconds(std::int64_t(std::ceil(1e9 / rate)));
        assert(!scheduler.ready(deadline - microseconds(900)));
        assert(scheduler.work_budget_ms(8, deadline) == .25);
        assert(scheduler.ready(deadline));
        assert(scheduler.begin(deadline));
        assert(!scheduler.begin(deadline));
        scheduler.configure(30); // live preview / rollback re-arms immediately
        assert(scheduler.ready(deadline) && scheduler.begin(deadline));
        assert(!scheduler.ready(deadline + milliseconds(1)));
        assert(scheduler.work_budget_ms(8, deadline + milliseconds(1)) == 8);
        scheduler.configure(0);
        assert(scheduler.ready(deadline));
    }
}

void persisted_live_rate_changes(const std::filesystem::path &directory) {
    host_settings::Session session;
    session.path = directory / "presentation-settings.ini";
    const settings::Settings unrelated{{"language", "ru-opening"}, {"no_limit", "0"}, {"music_pack", "music 日本/pack.txt"}};
    settings::atomic_ini(session.path, unrelated);
    hp::Boundary boundary;
    boundary.ee_vblank();
    int applied = 60;
    const auto setter = [&](const settings::Video &video, std::string &) {
        applied = video.fps;
        boundary.configure(video.fps);
        return true;
    };
    for (int rate : settings::presentation_rates) {
        session.edit();
        session.draft.fps = rate;
        assert(session.apply(0, setter) && session.preview && applied == rate);
        assert(session.apply(1, setter) && !session.preview);
        const auto saved = settings::read_player(session.path);
        assert(saved.at("fps_limit") == std::to_string(rate));
        for (const auto &[key, value] : unrelated) assert(saved.at(key) == value);
        assert(boundary.snapshot().ee == 1 && boundary.snapshot().presents == 0);
    }
    session.current.fps = 60;
    for (bool focused : {true, false}) {
        session.edit(); session.draft.fps = 240;
        assert(session.apply(100, setter) && applied == 240);
        assert(boundary.begin(zero));
        assert(session.tick(focused ? 15100 : 101, focused, setter));
        assert(!session.preview && applied == 60);
        assert(boundary.begin(zero)); // rollback changes only the schedule
        assert(boundary.snapshot().ee == 1);
    }
    session.edit(); session.draft.fps = 200;
    assert(session.apply(100, setter));
    settings::save_video(session.path, settings::read_player(session.path), settings::Video{}); // concurrent writer
    assert(!session.keep(setter) && !session.preview && applied == 60);
}

void source_catchup_protects_ordered_ingress() {
    hp::SourceCatchup recovery;
    assert(recovery.allow_visual(0, 20, false, zero));
    assert(recovery.source_limit()==1);
    assert(recovery.source_budget_ms(.25,true)==.25);
    assert(recovery.source_budget_ms(.25,false)==1.0);
    recovery.admitted(20,zero);
    // Without a queued successor interpolation remains unconstrained.
    assert(recovery.allow_visual(0, 20, false, zero + 1ms));
    assert(!recovery.allow_visual(1, 20, false, zero + 2ms));
    assert(!recovery.allow_visual(2, 20, false, zero + 3ms));
    assert(recovery.source_limit()==4);
    assert(recovery.source_budget_ms(.25,true)==4.0 && recovery.source_budget_ms(.25,false)==4.0);
    assert(!recovery.allow_visual(1, 21, false, zero + 10ms));
    assert(recovery.allow_visual(1, 22, false, zero + 20ms));
    // Admission may fail for lack of a drawable. Keep the opportunity.
    assert(recovery.allow_visual(1, 22, false, zero + 21ms));
    recovery.admitted(22,zero + 21ms);
    assert(!recovery.allow_visual(1, 22, false, zero + 53ms));
    assert(recovery.allow_visual(1, 22, false, zero + 54ms));
    assert(!recovery.allow_visual(256, 26, false, zero + 70ms));
    assert(recovery.allow_visual(256, 26, false, zero + 71ms));
    assert(recovery.source_limit()==4 && recovery.source_budget_ms(.25,true)==4.0);
    recovery.admitted(26,zero + 71ms);
    assert(recovery.allow_visual(256, 26, true, zero + 72ms)); // exact capture / menu
    assert(recovery.source_limit()==1 && recovery.source_budget_ms(.25,false)==1.0);
    assert(recovery.peak_pending() == 256 && recovery.episodes() == 2);
    assert(recovery.deferred_turns() == 5);

    hp::SourceCatchup burst;
    assert(burst.allow_visual(0, 0, false, zero));
    burst.admitted(0,zero);
    assert(!burst.allow_visual(2, 2, false, zero+20ms));
    assert(!burst.allow_visual(3, 3, false, zero+29ms));
    assert(burst.allow_visual(2, 3, false, zero+30ms));
    assert(burst.allow_visual(2, 3, false, zero+31ms)); // drawable arrived late
    burst.admitted(3,zero+41ms);
    assert(!burst.allow_visual(2, 6, false, zero+71ms)); // sustained overload
    assert(burst.allow_visual(0, 8, false, zero+75ms));
    burst.admitted(8,zero+85ms);
    assert(burst.allow_visual(2, 11, false, zero+115ms));

    // Synthetic single-owner overload: 10 ms source cost + 10 ms visual
    // cost cannot both fit a 16 ms period. Source-only work can keep up.
    // Every ordered source must finish; optional samples may be deferred.
    auto simulate = [](bool protect) {
        hp::SourceCatchup policy;
        std::uint64_t issued = 0, consumed = 0, shown = 0, peak = 0;
        int source_remaining = 0, visual_remaining = 0, due = 0;
        for (int t = 0; t < 16000; ++t) {
            if (t % 16 == 0) ++issued;
            const auto backlog = issued - consumed;
            peak = std::max(peak, backlog);
            if (visual_remaining) {
                --visual_remaining;
                continue;
            }
            if (!source_remaining && t >= due &&
                (!protect || policy.allow_visual(backlog, consumed, false, zero + milliseconds(t)))) {
                policy.admitted(consumed, zero + milliseconds(t));
                ++shown;
                visual_remaining = 9;
                due = t + 16;
                continue;
            }
            if (backlog) {
                if (!source_remaining) source_remaining = 10;
                if (!--source_remaining) ++consumed;
            }
        }
        assert(shown > 100); // no starvation of display
        return std::pair{issued - consumed, peak};
    };
    const auto unprotected = simulate(false);
    const auto protected_run = simulate(true);
    assert(unprotected.first > 100);
    assert(protected_run.first <= 3 && protected_run.second <= 5);
}

// Simulate a single graphics owner, with source seals at 60 Hz and visual
// slots at 120 Hz. Both kinds of work need the owner. A second sample of
// an old publication must not continually jump ahead of a ready successor.
void source_turns_during_recording_pressure(bool jitter) {
    hp::Boundary cap;
    cap.configure(120);
    hp::SourceCatchup policy;
    constexpr unsigned frames=1200;
    std::mt19937 rng(392);
    const auto noise=[&] { return jitter ? microseconds(int(rng()%5201)-2600) : 0us; };
    // Precompute source costs separately so admission never changes them.
    std::array<microseconds,frames+1> costs;
    for (auto &cost:costs) cost=(jitter ? 10500us : 10ms)+noise();
    auto now=zero, next=zero, last=zero, ready=zero, acquired=zero;
    auto work=0us;
    unsigned issued=0,consumed=0,displayed=0;
    std::vector<microseconds> gaps,ages;
    while (consumed<frames) {
        while (now>=next && issued<frames) { ++issued;next+=16667us; }
        const auto pending=issued-consumed;
        const bool allow=policy.allow_visual(pending,consumed,false,now);
        if (consumed && now>=ready && acquired==zero) acquired=now+(jitter ? 100us : 0us);
        const bool drawable=allow && acquired!=zero && now>=acquired;
        const bool capped=drawable && !cap.ready(now);
        if (drawable && !capped && cap.begin(now)) {
            now+=10ms+noise();
            policy.admitted(consumed,now);
            acquired=zero;
            ready=now+(jitter ? 800us : 0us);
            if (displayed!=consumed) {
                if (displayed) gaps.push_back(duration_cast<microseconds>(ready-last));
                ages.push_back(duration_cast<microseconds>(ready-(zero+16667us*(consumed-1))));
                displayed=consumed;
                last=ready;
            }
        }
        if (!pending) { now+=100us;continue; }
        if (!work.count()) work=costs[consumed]+(consumed%40==29 ? 24ms : 0ms);
        const auto budget=policy.source_budget_ms(cap.work_budget_ms(1.,now),capped);
        const auto slice=std::min(work,microseconds(static_cast<int>(budget*1000)));
        now+=slice;
        work-=slice;
        if (!work.count()) ++consumed;
    }
    assert(ages.size()>600 && policy.peak_pending()<=4);
    std::sort(gaps.begin(),gaps.end());
    std::sort(ages.begin(),ages.end());
    const auto gap=gaps[(gaps.size()-1)*95/100], age=ages[(ages.size()-1)*95/100];
    std::cout<<"jitter="<<jitter<<" fresh="<<ages.size()<<" gap_p95_us="<<gap.count()
             <<" age_p95_us="<<age.count()<<'\n';
    assert(gap<=(jitter ? 39ms : 50ms));
    assert(age<=(jitter ? 45ms : 50ms));
    assert(gaps.back()<=70ms);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    if (std::string_view(argv[1]) == "route") {
        hp::completed(false,1);
        hp::completed(true,0);
        for (std::uint64_t source=8;source<36008;++source) hp::completed(true,source);
        hp::completed(true,36008);
        hp::finish_source_ack_route();
        hp::finish_source_ack_route();
        return 0;
    }
    source_catchup_protects_ordered_ingress();
    source_turns_during_recording_pressure(false);
    source_turns_during_recording_pressure(true);
    rates_and_clock_independence();
    phase_stall_and_live_change();
    every_output_uses_one_deadline();
    cap_publication_without_completion();
    bounded_distribution_and_failure();
    scheduled_deadlines();
    persisted_live_rate_changes(std::filesystem::absolute(argv[1]));
    for (const char *bad:{"",":3","0:3","2:1","3:","2:3:4","+2:3","2:4098","1:18446744073709551616"})
        assert(!hp::SourceAckWindow::parse(bad).first);
    assert(hp::SourceAckWindow::parse("2:4097").includes(4097));
    assert(hp::SourceAckWindow::parse("200:200").includes(200));
    const auto disjoint=hp::SourceAckSelection::parse("30320:30570,34820:34920");
    assert(disjoint.count==2 && disjoint.includes(30570) && disjoint.includes(34820) && !disjoint.includes(32000));
    for (const char *bad:{"1:2,",",1:2","1:2,,4:4","1:3,3:5","3:5,1:2","1:4096,9001:9001",
                          "1:1,2:2,3:3,4:4,5:5,6:6,7:7,8:8,9:9"})
        assert(!hp::SourceAckSelection::parse(bad).count);
    hp::completed(true,199);
    hp::completed(true,200);
    hp::completed(false,201);
    hp::completed(true,0);
    hp::completed(true,202);
    hp::completed(true,203);
    std::cout << "presentation presets, independent clocks, live settings, bounded median/p95/p99 and concurrency PASS\n";
}
