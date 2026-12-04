// Exercise the SDL host, source publication and SoundPipe with deterministic
// device consumption and clock ticks. A yield advances the final sub-ms wait.
#include "window.cpp"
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
    const TimedSourcePost post{token, begin, end};
    pace(&post);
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

void device_wait(bool clock_paced) {
    ps2::g_options.pal = false;
    ps2sound::SoundPipe pipe;
    g_pipe = &pipe;
    Device device;
    assert(g_audio.start(0, device));
    drain = true;
    fill_audio(clock_paced ? 272 : 100);
    Clock::time_point begin, end;
    const TimedSourcePost post{1, begin, end};
    auto start = counter;
    pace(&post);
    assert(counter > start && counter - start < frequency);
    assert(posted.size() == 1 && posted.back().at == start);
    if (!clock_paced) {
        assert(!pipe.full());
        drain = false;
        fill_audio(400);
        start = counter;
        pace(&post);
        assert(counter - start >= frequency && counter - start < 2 * frequency);
        start = counter;
        pace(&post);
        assert(counter - start < frequency / 10 && posted.size() == 3);
        step(2, frequency / 60);
    }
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
    else if (mode == "audio") device_wait(false);
    else if (mode == "ceiling") device_wait(true);
    else {
        assert(mode == "clock");
        for (bool pal : {false, true})
            for (bool device : {false, true}) cadence(pal, device);
    }
}
