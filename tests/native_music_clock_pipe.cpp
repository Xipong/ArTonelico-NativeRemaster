#include "stretch.hpp"
#include "at1_native_music.hpp"
#include <cmath>
#include <cassert>
#include <atomic>
#include <thread>
#include <vector>
// Compile the unchanged production window adapter, not a reimplementation.
ps2sound::SoundPipe *g_pipe{};
#include "music_clock_window.inc"
int main() {
    assert(!music_trace_pipe_clock().pipe_valid);
    ps2sound::PipeConfig config; config.stretch=false; config.restart_ms=0;
    ps2sound::SoundPipe pipe(config); g_pipe=&pipe;
    std::vector<std::int16_t> pcm(4096*2, 1234), out(256*2);
    pipe.push(pcm.data(),4096,0.0);
    pipe.render(out.data(),256,0.01);
    auto clock=music_trace_pipe_clock();
    auto stats=pipe.stats();
    assert(clock.pipe_valid && !clock.timeline_valid);
    assert(clock.accepted_frames==4096 && clock.dropped_frames==0);
    assert(clock.played_frames==stats.played && clock.silence_frames==stats.silence);
    assert(clock.source_position_frames==static_cast<std::uint64_t>(stats.consumed));
    // Flush jumps nominal source position, not the number of delivered frames.
    pipe.flush();pipe.render(out.data(),256,0.02);
    clock=music_trace_pipe_clock();
    assert(clock.source_position_frames==4096 && clock.played_frames<4096);
    std::atomic<bool> done{false};
    std::thread device([&] {
        for (unsigned n=0;n<20000;++n) pipe.render(out.data(),256,0.03+n/1000.0);
        done=true;
    });
    // Producer-owner reads; callback only mutates device-owned fields under its
    // existing mutex. A busy snapshot may be absent, never partly initialized.
    do {
        clock=music_trace_pipe_clock();
        if(clock.pipe_valid) assert(clock.accepted_frames==4096 && clock.source_position_frames==4096);
        else assert(clock.accepted_frames==0 && clock.played_frames==0);
    } while(!done.load());
    device.join();
}
