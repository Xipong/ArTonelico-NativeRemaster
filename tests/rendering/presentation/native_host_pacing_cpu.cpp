#include "simulation_clock.hpp"
#include "ps2/at1_hitch_history.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
#include <cstdint>
#include <cmath>

namespace ps2 { struct { bool pal = false; } g_options; }
host_simulation::Clock g_simulation_clock;
std::uint64_t counter = 0;
constexpr std::uint64_t frequency = 6'000'000;
bool unlimited = false, use_audio_clock = false, drains_audio = false;
bool no_limit() { return unlimited; }
bool audio_paced() { return use_audio_clock; }
std::uint64_t SDL_GetPerformanceCounter() { return counter; }
std::uint64_t SDL_GetPerformanceFrequency() { return frequency; }
double audio_seconds() { return double(counter) / frequency; }
struct Audio { unsigned device = 0; unsigned id() const { return device; } } g_audio;
struct Pipe {
    double queued = 90;
    bool full() const { return queued > 80; }
    double queued_ms() const { return queued; }
    void frame(double) {}
    void note_wait(double waited) { assert(waited >= 0 && waited < 2); }
} audio_pipe;
Pipe *g_pipe = &audio_pipe;
void note_audio() {}
void SDL_Delay(unsigned ms) {
    counter += frequency / 1000 * ms;
    if (drains_audio) audio_pipe.queued = std::max(0.0, audio_pipe.queued - ms * 2);
}
struct Post { std::uint64_t at, target, frequency; bool clock_only_wait; };
std::vector<Post> posts;
struct TimedSourcePost {
    std::uint64_t source=1;
    void post(std::uint64_t target = 0, std::uint64_t hz = 0, bool clock_only_wait = false) const {
        posts.push_back({counter, target, hz, clock_only_wait});
    }
};
void wait_until(std::uint64_t target) { counter = std::max(counter, target); }
/* PRODUCTION_PACE */

int main() {
    TimedSourcePost post;
    // Clock pacing preserves original tick cadence with and without audio.
    for (bool pal : {false, true}) for (unsigned device : {0u, 1u}) {
        g_simulation_clock = {};
        ps2::g_options.pal = pal;
        g_audio.device = device;
        audio_pipe.queued = 90;
        counter = frequency;
        posts.clear();
        const auto period = frequency / (pal ? 50 : 60);
        const auto start = counter;
        for (unsigned i = 0; i <= 120; ++i) {
            pace(&post);
            assert(counter == start + i * period);
            assert(posts.back().target == counter && posts.back().frequency == frequency);
            assert(posts.back().at <= posts.back().target && posts.back().clock_only_wait);
        }
        assert(posts.size() == 121); // one posted source per actual game action
        counter += 3 * frequency;
        const auto resumed = counter;
        pace(&post);
        assert(counter == resumed); // no accumulated catch-up after a long pause
        pace(&post);
        assert(counter == resumed + period);
    }
    // Unlimited mode performs the action once, without fabricating timed evidence.
    unlimited = true;
    auto before = counter;
    posts.clear();
    pace(&post);
    assert(counter == before && posts.size() == 1 && posts[0].frequency == 0 && !posts[0].clock_only_wait);
    unlimited = false;

    // A real audio wait completes once the device drains; no future source edge
    // is promised from this independently clocked branch.
    g_simulation_clock = {};
    g_audio.device = 1;
    use_audio_clock = drains_audio = true;
    audio_pipe.queued = 100;
    before = counter;
    posts.clear();
    pace(&post);
    assert(counter > before && counter - before < frequency);
    assert(!audio_pipe.full() && posts.size() == 1 && posts[0].frequency == 0 && !posts[0].clock_only_wait);

    // Stalled audio cannot hold game progress indefinitely. Subsequent work
    // advances on the game clock until the device becomes usable again.
    drains_audio = false;
    audio_pipe.queued = 400;
    before = counter;
    pace(&post);
    assert(counter - before >= frequency && counter - before < 2 * frequency);
    before = counter;
    pace(&post);
    assert(counter - before < frequency / 10);
    assert(posts.back().frequency == frequency && !posts.back().clock_only_wait);

    g_simulation_clock = {};
    use_audio_clock = false;
    drains_audio = true;
    audio_pipe.queued = host_simulation::Clock::audio_ceiling_ms + 2;
    pace(&post);
    assert(posts.back().frequency == frequency && !posts.back().clock_only_wait);
    std::puts("host pacing: source cadence, post ordering and stalled-device progress PASS");
}
