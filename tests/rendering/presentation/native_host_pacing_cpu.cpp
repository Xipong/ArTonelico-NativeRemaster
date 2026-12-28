// Exercise the SDL host, source publication and SoundPipe with deterministic
// device consumption and clock ticks. A yield advances the final sub-ms wait.
#include "window/pacing.hpp"
#include "window/audio.hpp"
#include "window/audio_state.hpp"
#include "presentation.hpp"
#include "ps2/system.hpp"
using namespace host_window;
#include <cassert>

namespace {
constexpr Uint64 frequency = 6'000'000;
Uint64 counter = frequency;
bool drain = false;
using Clock = std::chrono::steady_clock;
struct Posted { Uint64 at; host_presentation::SourceStamp stamp; };
std::vector<Posted> posted;

struct Device {
    std::uint32_t open() { return 1; }
    void flush() {}
    void resume(std::uint32_t) {}
    void close(std::uint32_t) {}
};

void fill_audio(unsigned ms) {
    std::vector<std::int16_t> samples(ms * 48 * 2, 500);
    g_pipe->push(samples.data(), samples.size() / 2, audio_seconds());
}

void step(unsigned token, Uint64 advance) {
    const auto before = Clock::now();
    const auto start = counter;
    const auto count = posted.size();
    Clock::time_point begin, end;
    const TimedSourcePost post{token, ps2::g_options.pal, ps2::post_present, true, begin, end};
    pace(post);
    assert(posted.size() == count + 1 && posted.back().stamp.token == token);
    assert(posted.back().at == start && counter == start + advance);
    assert(begin <= end && posted.back().stamp.period == std::chrono::ceil<Clock::duration>(std::chrono::seconds(1)) / (ps2::g_options.pal ? 50 : 60));
    const auto delta = std::chrono::nanoseconds(advance * 1'000'000'000 / frequency);
    const auto deadline = posted.back().stamp.deadline;
    if (deadline == Clock::time_point{}) {
        // The host discards a real observation preempted for more than 50 us.
        assert(end - before > std::chrono::microseconds(50));
    } else {
        assert(deadline >= before + delta && deadline <= end + delta);
    }
}

void cadence(bool pal, bool audio) {
    ps2::g_options.pal = pal;
    ps2sound::SoundPipe pipe;
    g_pipe = &pipe;
    Device device;
    if (audio) { assert(g_audio.start(0, device)); fill_audio(90); }
    g_simulation_clock = {};
    counter = frequency;
    const auto period = frequency / (pal ? 50 : 60);
    for (unsigned i = 0; i <= 120; ++i) step(i + 1, i ? period : 0);
    counter += 3 * frequency;
    step(122, 0);
    step(123, period);
    g_audio.stop(device);
    g_pipe = nullptr;
}

void device_ceiling() {
    ps2::g_options.pal = false;
    ps2sound::SoundPipe pipe;
    g_pipe = &pipe;
    Device device;
    assert(g_audio.start(0, device));
    drain = true;
    fill_audio(272);
    Clock::time_point begin, end;
    const TimedSourcePost post{1, ps2::g_options.pal, ps2::post_present, true, begin, end};
    auto start = counter;
    pace(post);
    assert(counter > start && counter - start < frequency);
    assert(posted.size() == 1 && posted.back().at == start);

    drain = false;
    fill_audio(400);
    start = counter;
    pace(post);
    assert(counter - start >= frequency && counter - start < 2 * frequency);
    step(2, 0); // Rebase the source deadline after the device stall.
    step(3, frequency / 60); // A stopped device does not keep throttling the source.

    pipe.device_discontinuity();
    std::int16_t sample[2]{};
    pipe.render(sample, 1, audio_seconds());
    fill_audio(75);
    const auto recovered_period = host_simulation::Clock::steered_period(frequency, false, 75);
    step(4, recovered_period); // Return directly to the steered deadline after the queue drains.
    g_audio.stop(device);
    g_pipe = nullptr;
}

void device_ceiling_stretched(bool pal) {
    ps2::g_options.pal = pal;
    g_simulation_clock = {};
    counter = frequency;
    posted.clear();
    ps2sound::SoundPipe pipe;
    g_pipe = &pipe;
    Device device;
    assert(g_audio.start(0, device));
    // A long producer frame extends the normal stretch allowance past the
    // hard wait ceiling. The callback then stops; keep publishing sources
    // after a single timeout, even before the audio queue has drained.
    fill_audio(80);
    pipe.frame(audio_seconds());
    counter += frequency * 235 / 1000;
    fill_audio(1);
    pipe.frame(audio_seconds());
    std::int16_t block[1024 * 2]{};
    pipe.render(block, 1024, audio_seconds());
    assert(pipe.tempo() < 1);
    for (unsigned i = 0; i < 13; ++i) {
        counter += frequency / 60;
        fill_audio(15);
        pipe.frame(audio_seconds());
    }
    assert(pipe.queued_ms() > host_simulation::Clock::audio_ceiling_ms && !pipe.full());
    Clock::time_point begin, end;
    const TimedSourcePost post{1, ps2::g_options.pal, ps2::post_present, true, begin, end};
    const auto start = counter;
    pace(post);
    assert(counter - start >= frequency && counter - start < 2 * frequency);
    assert(posted.size() == 1 && posted.front().at == start);
    const auto period = host_simulation::Clock::period(frequency, pal);
    step(2, 0); // Rebase after the one permitted wait, not another second.
    step(3, period);
    step(4, period);
    pipe.device_discontinuity();
    pipe.render(block, 1024, audio_seconds());
    fill_audio(75);
    step(5, host_simulation::Clock::steered_period(frequency, pal, 75));
    g_audio.stop(device);
    g_pipe = nullptr;
}

}

extern "C" Uint64 __wrap_SDL_GetPerformanceFrequency() {return frequency;}
extern "C" Uint64 __wrap_SDL_GetPerformanceCounter() {return counter;}
extern "C" int __wrap_sched_yield() {++counter; return 0;}
extern "C" void __wrap_SDL_Delay(Uint32 ms) {
    counter += ms * (frequency / 1000);
    if (drain) {
        std::vector<std::int16_t> samples(ms * 96 * 2);
        g_pipe->render(samples.data(), samples.size() / 2, audio_seconds());
    }
}

namespace ps2 {
Options g_options{};
std::uint64_t frames_run() {return 1;}
void post_present() {posted.push_back({counter, host_presentation::source_stamp});}
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string_view mode = argv[1];
    if (mode == "unlimited") step(1, 0);
    else if (mode == "ceiling") device_ceiling();
    else if (mode == "stretched-ceiling") {
        for (const bool pal : {false,true}) device_ceiling_stretched(pal);
    }
    else {
        assert(mode == "clock");
        for (bool pal : {false, true})
            for (bool device : {false, true}) cadence(pal, device);
    }
}
