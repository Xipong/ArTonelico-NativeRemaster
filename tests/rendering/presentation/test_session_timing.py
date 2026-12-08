"""Whole-session timing retention through the actual fixed-size collection owner."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_source_stalls_survive_later_presents_and_keep_phase_identity(tmp_path):
    source = tmp_path / 'session.cpp'
    source.write_text(r'''
#include "ps2/at1_session_timing.hpp"
#include <cassert>
#include <cstring>
#include <thread>
using namespace ps2::session_timing;

int main() {
    Session trace;
    SourceReceipt ticket;
    const Time base{10s};
    ticket = trace.ready(1, 3, base);
    trace.published(1, 3, base + 1ms);
    trace.received(ticket, base + 2ms);
    trace.acknowledged(ticket, true, base + 4ms);
    trace.observe(Metric::present_gap, 1, 3, base + 4ms);
    trace.observe(Metric::ee_gap, 1, 3, base);
    // The game stops producing new images, while a presenter repeats the old
    // one at 250 Hz. Present cadence alone must not erase the producer stall.
    for (unsigned n = 1; n <= 50; ++n) {
        trace.observe(Metric::present_gap, 0, 0, base + 4ms + n * 4ms);
        trace.acknowledged({}, true, base + 4ms + n * 4ms);
    }
    ticket = trace.ready(2, 3, base + 200ms);
    // Render receipt may race the return from queue publication.
    trace.received(ticket, base + 202ms);
    trace.published(2, 3, base + 203ms);
    trace.acknowledged(ticket, true, base + 220ms);
    trace.acknowledged(ticket, true, base + 221ms); // duplicate ACK never advances a new-image clock
    trace.observe(Metric::ee_gap, 2, 3, base + 200ms);
    // A long phase finishing after the gap was recorded still joins it.
    trace.phase({"pipeline-compile", "window", 2, 17, 0, base + 10ms, base + 209ms});
    trace.phase({"readback", "ee", 2, 0, 0, base + 100ms, base + 180ms});
    for (unsigned n = 3; n != 2003; ++n) {
        const auto now = base + 220ms + (n-2) * 16ms;
        ticket = trace.ready(n, 3, now);
        trace.received(ticket, now + 2ms);
        trace.published(n, 3, now + 3ms);
        trace.acknowledged(ticket, true, now + 4ms);
        trace.observe(Metric::ee_gap, n, 3, now);
        trace.observe(Metric::present_gap, 0, 0, now + 4ms);
        trace.phase({"ordinary-work", "window", n, 0, 0, now, now + 1ms});
    }
    const auto ready = trace.snapshot(Metric::source_ready_gap);
    assert(ready.samples == 2001 && ready.retained == worst_capacity);
    assert(ready.worst[0].frame == 2 && ready.worst[0].epoch == 3 && ready.worst[0].duration() == 200ms);
    assert(ready.worst[0].previous_frame == 1 && ready.worst[0].previous_epoch == 3);
    assert(!std::strcmp(ready.worst[0].reasons[0].span.phase, "pipeline-compile"));
    assert(ready.worst[0].reasons[0].overlap == 190ms);
    assert(ready.worst[0].reasons[1].overlap == 80ms); // overlapping durations are never summed
    const auto published = trace.snapshot(Metric::source_publish_gap);
    assert(published.worst[0].duration() == 202ms);
    const auto shown = trace.snapshot(Metric::source_present_gap);
    assert(shown.samples == 2001 && shown.worst[0].duration() == 216ms);
    const auto delay = trace.snapshot(Metric::source_to_present);
    assert(delay.samples == 2002 && delay.worst[0].duration() == 20ms);
    assert(trace.snapshot(Metric::source_handoff).worst[0].duration() == 2ms);
    Session::CrashSample crash;
    assert(trace.crash_sample(Metric::source_ready_gap, crash));
    assert(crash.frame == 2 && crash.epoch == 3 && crash.end - crash.begin == 200'000'000);
    assert(!std::strcmp(crash.phase, "pipeline-compile") && crash.overlap == 190'000'000);
    // A new worst late in the session displaces an older lesser sample.
    ticket = trace.ready(2003, 3, base + 220ms + 2000 * 16ms + 500ms);
    assert(trace.snapshot(Metric::source_ready_gap).worst[0].frame == 2003);
    // Rewind reuses a frame number in a new source epoch; it is a new image.
    ticket = trace.ready(1, 4, base + 40s);
    trace.published(1, 4, base + 40s + 1ms);
    trace.acknowledged(ticket, true, base + 40s + 2ms);
    assert(trace.snapshot(Metric::source_to_present).samples == 2003);
    // The user intentionally leaves the quick menu open. Preserve old records,
    // rearm clocks and do not rank that deliberate 100-second dwell as a hitch.
    trace.pause(true, base + 40s + 3ms);
    trace.pause(false, base + 140s);
    ticket = trace.ready(2, 4, base + 140s);
    trace.published(2, 4, base + 140s + 1ms);
    trace.acknowledged(ticket, true, base + 140s + 2ms);
    assert(trace.snapshot(Metric::source_present_gap).worst[0].duration() < 100s);
    trace.write(stdout);

    // Vblank tokens keep flowing, but the game selects no new display image.
    // Transport cadence is healthy while authored-image cadence must expose it.
    Session authored;
    authored.image_selected(100, 10, 20, 1, 7, base);
    for (unsigned n = 1; n <= 1000; ++n) {
        const auto now = base + (n-1) * 16ms;
        ticket = authored.ready(n, 3, now);
        authored.published(n, 3, now + 1ms);
        authored.acknowledged(ticket, true, now + 2ms);
        authored.observe(Metric::present_gap, n, 3, now + 2ms);
    }
    assert(authored.snapshot(Metric::source_present_gap).samples == 999);
    assert(authored.snapshot(Metric::source_present_gap).worst[0].duration() == 16ms);
    assert(authored.snapshot(Metric::new_image_present_gap).samples == 0);
    assert(authored.snapshot(Metric::image_to_present).samples == 1);
    authored.image_selected(1100, 10, 20, 2, 8, base + 16s);
    ticket = authored.ready(1001, 3, base + 16s + 1ms);
    authored.image_selected(1101, 10, 20, 3, 9, base + 16s + 2ms);
    authored.acknowledged(ticket, true, base + 16s + 9ms);
    const auto images = authored.snapshot(Metric::new_image_present_gap);
    assert(images.samples == 1 && images.worst[0].duration() == 16s + 7ms);
    assert(images.worst[0].frame == 1001 && images.worst[0].epoch == 3);
    assert(images.worst[0].image.serial == 2 && images.worst[0].image.lifetime == 20);
    assert(images.worst[0].image.epoch == 10 && images.worst[0].image.counter == 8);
    assert(authored.snapshot(Metric::image_publish_gap).worst[0].duration() == 16s);
    assert(authored.snapshot(Metric::image_to_present).worst[0].duration() == 9ms);
    ticket = authored.ready(1002, 3, base + 16s + 16ms);
    authored.acknowledged(ticket, true, base + 16s + 18ms);
    assert(authored.snapshot(Metric::new_image_present_gap).samples == 2);
    assert(authored.snapshot(Metric::image_to_present).worst[0].image.serial == 3);
    // A replacement resource lifetime is distinct even when serial/counter repeat.
    authored.image_selected(1102, 11, 21, 3, 9, base + 16s + 19ms);
    ticket = authored.ready(1003, 3, base + 16s + 20ms);
    authored.acknowledged(ticket, true, base + 16s + 22ms);
    assert(authored.snapshot(Metric::new_image_present_gap).samples == 3);

    // Failed source ACK, followed by a successful retained-color retry: image
    // visibility starts there without manufacturing a successful source ACK.
    Session retry;
    retry.image_selected(100, 10, 20, 1, 7, base);
    ticket = retry.ready(1, 3, base + 1ms);
    retry.acknowledged(ticket, false, base + 2ms);
    retry.image_visible(ticket, base + 10ms);
    retry.image_visible(ticket, base + 20ms);
    assert(retry.snapshot(Metric::source_to_present).samples == 0);
    assert(retry.snapshot(Metric::source_present_gap).samples == 0);
    assert(retry.snapshot(Metric::image_to_present).samples == 1);
    assert(retry.snapshot(Metric::image_to_present).worst[0].duration() == 10ms);
    ticket = retry.ready(2, 3, base + 30ms);
    retry.acknowledged(ticket, true, base + 32ms);
    assert(retry.snapshot(Metric::image_to_present).samples == 1);
    assert(retry.snapshot(Metric::new_image_present_gap).samples == 0);
    retry.image_selected(101, 10, 20, 2, 8, base + 40ms);
    ticket = retry.ready(3, 3, base + 41ms);
    retry.acknowledged(ticket, true, base + 42ms);
    assert(retry.snapshot(Metric::new_image_present_gap).worst[0].duration() == 32ms);

    // Menu rendering continues after the EE starts intentionally waiting.
    // Its expensive first Present and already queued source remain measured.
    Session menu;
    menu.observe(Metric::ee_gap, 1, 0, base);
    menu.observe(Metric::present_gap, 1, 0, base + 2ms);
    menu.image_selected(1, 10, 20, 1, 1, base);
    ticket = menu.ready(1, 3, base);
    menu.acknowledged(ticket, true, base + 2ms);
    menu.image_selected(2, 10, 20, 2, 2, base + 15ms);
    ticket = menu.ready(2, 3, base + 16ms);
    menu.observe(Metric::ee_gap, 2, 0, base + 16ms);
    menu.pause(true, base + 16ms);
    menu.received(ticket, base + 190ms);
    menu.acknowledged(ticket, true, base + 200ms);
    menu.observe(Metric::present_gap, 2, 0, base + 200ms);
    assert(menu.snapshot(Metric::present_gap).worst[0].duration() == 198ms);
    assert(menu.snapshot(Metric::source_present_gap).samples == 1);
    assert(menu.snapshot(Metric::source_present_gap).worst[0].duration() == 198ms);
    assert(menu.snapshot(Metric::new_image_present_gap).samples == 1);
    assert(menu.snapshot(Metric::new_image_present_gap).worst[0].duration() == 198ms);
    assert(menu.snapshot(Metric::source_handoff).worst[0].duration() == 174ms);
    assert(menu.snapshot(Metric::image_to_present).worst[0].duration() == 185ms);
    for (unsigned n = 1; n <= 6250; ++n)
        menu.observe(Metric::present_gap, 0, 0, base + 200ms + n * 16ms);
    menu.pause(false, base + 100s + 200ms);
    menu.observe(Metric::ee_gap, 3, 0, base + 100s + 220ms);
    ticket = menu.ready(3, 3, base + 100s + 220ms);
    assert(menu.snapshot(Metric::ee_gap).worst[0].duration() == 20ms);
    assert(menu.snapshot(Metric::source_ready_gap).worst[0].duration() == 20ms);
    assert(menu.snapshot(Metric::present_gap).worst[0].duration() == 198ms);
    menu.acknowledged(ticket, true, base + 100s + 222ms);
    // Normalizing the producer start must not attach an idle menu phase
    // from the excluded dwell to the newly measured active interval.
    menu.phase({"menu-idle", "window", 0, 0, 0, base + 100s + 199ms, base + 100s + 200ms});
    menu.phase({"resume-work", "ee", 4, 0, 0, base + 100s + 202ms, base + 100s + 220ms});
    menu.image_selected(4, 10, 20, 3, 3, base + 100s + 230ms);
    const auto resumed_image = menu.snapshot(Metric::image_publish_gap).worst[0];
    assert(resumed_image.duration() == 31ms);
    assert(!std::strcmp(resumed_image.reasons[0].span.phase, "resume-work"));
    for (const auto &reason : resumed_image.reasons)
        assert(!reason.span.phase || std::strcmp(reason.span.phase, "menu-idle"));
    ticket = menu.ready(4, 3, base + 100s + 231ms);
    menu.acknowledged(ticket, true, base + 100s + 232ms);
    assert(menu.snapshot(Metric::source_present_gap).samples == 3);
    assert(menu.snapshot(Metric::source_present_gap).worst[0].duration() == 198ms);
    assert(menu.snapshot(Metric::new_image_present_gap).samples == 2);
    assert(menu.snapshot(Metric::new_image_present_gap).worst[0].duration() == 198ms);

    // The producer can pass the same modulo slot several times while an
    // already recorded WSI receipt and its original bank are still in flight.
    Session backlog;
    backlog.image_selected(1, 11, 20, 55, 1, base);
    const auto held = backlog.ready(1, 3, base + 1ms);
    backlog.image_selected(2, 11, 20, 56, 2, base + 2ms);
    for (unsigned n=2; n<=200; ++n) backlog.ready(n, 3, base + n*1ms);
    backlog.received(held, base + 2s);
    backlog.pause(true, base + 3s);
    backlog.pause(false, base + 4s);
    backlog.acknowledged(held, true, base + 5s);
    assert(backlog.snapshot(Metric::source_handoff).worst[0].duration() == 1999ms);
    assert(backlog.snapshot(Metric::source_to_present).worst[0].duration() == 3999ms);
    assert(backlog.snapshot(Metric::image_to_present).worst[0].image.serial == 55);
    assert(backlog.snapshot(Metric::image_to_present).worst[0].duration() == 4s);

    // Render time, changed visual inputs and Present are independent clocks.
    // A static scene rendered at 250 Hz is not 250 new visual states per second.
    Session visual;
    for(unsigned n=1;n<=50;++n) {
        const auto now=base+n*4ms;
        visual.rendered(n,8,now,now+1ms);
        visual.visual_presented(n,8,100,now+1ms,now+2ms);
    }
    assert(visual.snapshot(Metric::render_cpu).samples==50);
    assert(visual.snapshot(Metric::render_cpu).total==50ms);
    assert(visual.snapshot(Metric::render_cpu).worst[0].duration()==1ms);
    assert(visual.snapshot(Metric::visual_state_present_gap).samples==0);
    assert(visual.snapshot(Metric::render_submit_to_present).samples==50);
    // A new pose can share the same EE source and display bank. Its identity
    // comes from the evaluated scene, not either producer counter.
    visual.visual_presented(51,8,101,base+205ms,base+206ms);
    visual.visual_presented(52,8,102,base+209ms,base+210ms);
    assert(visual.snapshot(Metric::visual_state_present_gap).samples==2);
    assert(visual.snapshot(Metric::visual_state_present_gap).worst[0].duration()==200ms);
    assert(visual.snapshot(Metric::source_present_gap).samples==0);
    // An unidentifiable raster does not manufacture evidence about motion.
    visual.visual_presented(53,8,0,base+213ms,base+214ms);
    visual.visual_presented(54,8,102,base+217ms,base+218ms);
    assert(visual.snapshot(Metric::visual_state_present_gap).samples==2);
    visual.visual_presented(55,9,102,base+221ms,base+222ms);
    assert(visual.snapshot(Metric::visual_state_present_gap).samples==3);
    visual.write(stdout);

    // Suspend the collector inside an observation. Neither publisher may
    // wait for its release, and the explicit snapshot must include both
    // entire streams in each publisher's original order.
    TimingInbox inbox;
    std::atomic<bool> entered{}, resume{};
    std::array<unsigned, 2> next{};
    std::thread collector([&] {
        inbox.post([&] {
            entered.store(true, std::memory_order_release);
            entered.notify_one();
            resume.wait(false, std::memory_order_acquire);
        });
    });
    entered.wait(false, std::memory_order_acquire);
    auto publish = [&](unsigned lane) {
        for (unsigned i = 0; i != 5000; ++i)
            inbox.post([&, lane, i] { assert(next[lane]++ == i); });
    };
    std::thread graphics(publish, 1);
    publish(0);
    graphics.join();
    resume.store(true, std::memory_order_release);
    resume.notify_one();
    collector.join();
    inbox.snapshot([&] { assert(next[0] == 5000 && next[1] == 5000); });

    Session concurrent;
    std::thread producer([&] {
        for (unsigned i = 1; i < 5000; ++i) {
            concurrent.ready(i, 1, base + i * 1ms);
            concurrent.published(i, 1, base + i * 1ms);
        }
    });
    std::thread consumer([&] {
        for (unsigned i = 1; i < 5000; ++i)
            concurrent.phase({"work", "window", i, 0, 0, base + i * 1ms, base + i * 1ms + 2ms});
    });
    for (unsigned i = 0; i < 5000; ++i)
        if (concurrent.crash_sample(Metric::source_ready_gap, crash))
            assert(crash.end >= crash.begin && crash.epoch == 1);
    producer.join();
    consumer.join();
    assert(concurrent.snapshot(Metric::source_ready_gap).samples == 4998);
}
''')
    binary = tmp_path / 'session'
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I', str(ROOT / 'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=30)
    result = subprocess.run([binary], check=True, capture_output=True, text=True, timeout=10)
    assert '[session-timing-series] metric=source-publish-gap' in result.stdout
    assert 'phase=pipeline-compile route=window frame=2 a=17' in result.stdout


def test_present_overlay_keeps_session_max_separate_from_recent_distribution(tmp_path):
    source = tmp_path / 'present.cpp'
    source.write_text(r'''
#include "presentation.hpp"
#include <cassert>
using namespace std::chrono;
int main() {
    host_presentation::Boundary boundary;
    const host_presentation::Clock::time_point base{10s};
    boundary.completed(true, base);
    boundary.completed(true, base + 500ms);
    for (unsigned n = 1; n <= 500; ++n) boundary.completed(true, base + 500ms + n * 4ms);
    const auto snapshot = boundary.snapshot();
    assert(snapshot.recent_intervals == 240 && snapshot.max_ms == 4 && snapshot.p99_ms == 4);
    assert(snapshot.session_max_ms == 500 && snapshot.intervals == 501);
}
''')
    binary = tmp_path / 'present'
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I', str(ROOT / 'upstream/runtime/host'), '-I', str(ROOT / 'native'),
                    str(source), '-o', str(binary)], check=True, timeout=30)
    subprocess.run([binary], check=True, timeout=10)
