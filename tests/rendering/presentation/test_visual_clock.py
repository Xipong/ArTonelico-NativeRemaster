"""A display clock observes 60 Hz simulation at arbitrary output rates."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_absolute_time_and_stalls(tmp_path):
    unit = tmp_path / "visual-clock.cpp"
    unit.write_text(r'''
#include "visual_clock.hpp"
#include <cassert>
#include <chrono>
#include <cstdint>
using VC = host_presentation::VisualClock;
using namespace std::chrono;
auto host(std::int64_t ns) { return VC::Clock::time_point(nanoseconds(ns)); }
int main() {
    constexpr std::int64_t second=1'000'000'000, origin=10*second;
    for (const int hz : {40,60,70,90,120,144,165,170,240,360}) {
        VC clock;
        std::int64_t last=-1;
        unsigned ticks=0, renders=0;
        for (int output=0; output<=hz*3; ++output) {
            const auto time=std::int64_t(output)*second/hz;
            const auto tick=unsigned(time*60/second);
            while (ticks<=tick) {
                const auto game=std::int64_t(ticks)*second/60;
                clock.publish(7,game,origin+game,second/60);
                ++ticks;
            }
            const auto value=clock.sample(host(origin+time));
            assert(value.epoch==7 && value.time_ns>=last);
            // Independent oracle: visual game time trails the 60 Hz game by
            // exactly one tick, to nanosecond quantization, for every rate.
            const auto expected=std::max<std::int64_t>(0,time-second/60);
            assert(std::abs(value.time_ns-expected)<=1);
            last=value.time_ns; ++renders;
        }
        assert(ticks==181 && renders==unsigned(hz*3+1));
        // Display polling cannot simulate ahead during a producer stall.
        assert(clock.sample(host(origin+9*second)).time_ns==3*second);
        clock.publish(7,2*second,origin+10*second,second/60);
        assert(clock.sample(host(origin+10*second)).time_ns==3*second);
        // A new world/save epoch may restart its own game clock.
        clock.publish(8,second,origin+11*second,second/60);
        assert(clock.sample(host(origin+11*second)).time_ns==second-second/60);
        clock.running(false,host(origin+11*second));
        assert(clock.sample(host(origin+30*second)).time_ns==second-second/60);
        clock.running(true,host(origin+30*second));
        assert(clock.sample(host(origin+30*second)).time_ns==second);
        clock.reset(); assert(!clock.sample(host(origin)));
    }
    // A jittering source handoff should not create repeated/long visual
    // steps while known endpoints bracket all 240 Hz output samples.
    {
        VC clock;
        constexpr std::int64_t period=second/60, early=8'000'000;
        constexpr auto step=period/4;
        std::int64_t tick=-2,previous=-1;
        for(int output=0;output<240;++output) {
            const auto elapsed=output*step;
            while(tick*period<=elapsed+early) {
                const auto game=second+tick*period;
                const auto jitter=tick%2 ? 3'000'000 : -3'000'000;
                clock.publish(1,game,origin+tick*period+jitter,period);
                ++tick;
            }
            const auto current=clock.sample(host(origin+elapsed)).time_ns;
            if(previous>=0)
                assert(std::abs(current-previous-step)<=period/32+2);
            previous=current;
        }
    }
    VC future;
    future.publish(3,second,origin+second,second/60);
    assert(future.sample(host(origin+second-second/120)).time_ns==second-second/60-second/120);
    assert(future.sample(host(origin+second),false).time_ns==second);
}
''')
    compiler = shlex.split(os.environ.get("CXX") or shutil.which("c++") or "g++")
    binary = tmp_path / "visual-clock"
    subprocess.run(compiler + ["-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "upstream/runtime/host"), str(unit), "-o", str(binary)], check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=10)
